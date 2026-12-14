/******************************************************************************
 * @file       XPainter.c
 * @brief      XPainter 绘图器类实现（对标 Qt 6.8 QPainter）
 * @author     XinYueC 团队
 * @note       本文件实现两种内置绘制后端：
 *             - 软件光栅后端（XPainter_begin_image 绑定）：所有绘制命令按
 *               当前变换/裁剪/透明度/合成模式逐像素输出到 XImage，采用
 *               Bresenham 画线、像素中心采样与 Alpha 合成，不依赖任何平台
 *               API，可直接用于嵌入式环境；
 *             - 指令录制后端（XPainter_begin_picture 绑定）：绘制命令原样
 *               转录为 XPicture 的可移植指令流（画线/填充矩形/绘制图像/
 *               保存/恢复），保存后可由任意 XPainter 回放。
 *             XPainter 自身是值样式上下文（不持有图像/图片所有权），
 *             save()/restore() 通过内部动态状态栈保存与恢复 XPainterState。
 ******************************************************************************/
#if XGUI_ON

#include "XSystem.h"

#include "XAlgorithm.h"
#include "XStringUtils.h" /* XStrtol：环境变量数值解析（对标 strtol，禁用 atoi）。 */
#include "XPrintf.h" /* 越界/未激活告警（对标 Qt qWarning）。 */
#include "XPainter.h"
#include "XFontFace.h"
#include "XPicture_Protected.h" /* 录制后端的命令记录协议（可见性下沉后须显式包含）。 */
#include "XMemory.h"
#include "XDateTime.h"
#if XPAINTDEVICE_ON
#include "XPaintDevice.h"
#endif /* XPAINTDEVICE_ON */
#if XPAINTER_PIXMAP_ON
#include "XPixmap.h"
#endif /* XPAINTER_PIXMAP_ON */
#if XGUIAPPLICATION_ON
#include "XGuiApplication.h"
#endif /* XGUIAPPLICATION_ON */
#if XSCREEN_ON
/* 字体 pt→px 换算的 dpr/logicalDpi 读取（XPainter_fontPixelSizeForScreen）。
   XGUIAPPLICATION_ON 下已随 XGuiApplication.h:45 传递引入，此显式包含
   保证「应用层关闭而屏幕层开启」的裁剪组合下仍可编译（无包含环：
   XScreen.h 仅依赖 XImage.h 等叶子头）。 */
#include "XScreen.h"
#endif /* XSCREEN_ON */
#if XPLATFORMINTEGRATION_ON && XGPU_ON
#include "XGpuRenderBackend.h"
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
#if XPAINTER_ON
/* 目标格式渲染内核表（span 级原语，对标 Skia blitter 按目标格式分派）：
   非预乘目标经 XRenderKernel_forFormat 取表按行加速；默认
   ARGB32_Premultiplied 目标不经此表，既有路径字节级不变。 */
#include "XRenderKernel.h"
#endif /* XPAINTER_ON */
#include <math.h>
#include <limits.h>
#if XFONT_FT_ON && XFONT_OUTLINE_ON && XPAINTER_PATH_ON
/* FreeType 模块接入（门 XFONT_FT_ON = XFONT_FT_FACE_ON，见 XFont_config.h；
 * XFONT_FT_RASTER 双档门已随自研扫描线字形光栅化器移除——字形 8 位
 * alpha 覆盖图由捆绑 FreeType（Library/freetype，最小模块集合见其
 * CMakeLists.txt）经 FT_Outline_Render DIRECT+AA 模式产出，普通矢量
 * 路径填充仍走自研覆盖光栅化器）。XFontFt.h 声明共享 FT_Library 单例
 * 访问器 XFontFt_library()（所有权与初始化失败锁存都收敛在 XFontFt，
 * painter 只改引用、绝不 FT_Done）。CMakeLists 侧已把捆绑包含目录
 * 前置（系统 fontconfig 的 freetype2 路径在后），<ft2build.h> 命中
 * 捆绑头而非系统头。 */
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_IMAGE_H
#include FT_OUTLINE_H
#include "XFontFt.h"
#endif /* XFONT_FT_ON && XFONT_OUTLINE_ON && XPAINTER_PATH_ON */

/* ========== 文本绘制工具前向声明（drawTextRect 使用，定义在文件末尾文本段） ========== */
typedef struct PainterBitmapFontTable
{
    int m_width;
    int m_height;
    int m_ascent;
    int m_descent;
    int m_rowBytes;
    int m_bpp;
    int m_unitsPerEm;
} PainterBitmapFontTable;
static PainterBitmapFontTable painterBitmapFont(const XFont* font);
static float painterBitmapScaleForTable(const XFont* font,
                                        const PainterBitmapFontTable* table);
static uint32_t painter8x16DecodeNext(const char** p);
/* 删除线/上划线条（drawText/drawTextRect 双路共用；定义在文本段）。 */
static void painterDrawStrikeOverline(XPainter* self, int x, int advance,
                                      int baselineY, uint32_t color,
                                      const PainterBitmapFontTable* table,
                                      float scale);
static void painter8x16DrawGlyphScaled(XPainter* painter, int x,
                                       int baselineY, uint32_t color,
                                       const unsigned char* glyph, float scale,
                                       const PainterBitmapFontTable* table,
                                       const XFontGlyphDsc* dsc);
static int painter8x16GlyphAdvance(const XFontGlyphDsc* dsc,
                                   const PainterBitmapFontTable* table,
                                   float scale);
static uint32_t painter8x16DecodeNextBounded(const char** p, const char* end);
/* 文本覆盖率对比曲线 LUT（定义在 text-contrast-gamma 段）：点阵 AA
 * 缩放路径与轮廓字混合端同曲线同口径（点阵链原为无 γ 直出，与轮廓
 * 字同屏浓淡分叉，见 painter8x16DrawGlyphAntialiased）。分档键为
 * painter 状态 DPR（见 painterTextBoostBand 注）。 */
static const uint8_t* painterTextContrastLut(float stateDpr);

/* 文本覆盖率对比曲线 LUT：与字形缓存无关的独立工具（定义必须位于
 * 轮廓缓存守卫之外——嵌入式裁掉轮廓字库后点阵路径仍要查表）。 */
static uint8_t g_textContrastLut[256];
static bool g_textContrastLutReady = false;
/* 构建当前 LUT 时所处的 dpr 分档（painterTextBoostBand 返回值，键=
 * painter 状态 DPR 的分档）：-1 未构建；分档变化（跨屏失效后首次
 * 查询、或换用状态 DPR 分档不同的 painter）在 painterTextContrastLut
 * 内比对后按新分档重建；XPainter_fontTableMemosInvalidate 置
 * g_textContrastLutReady=false 强制整体失效。 */
static int g_textContrastLutDprBand = -1;

/* ========== 细笔光学加深（中带定点提升，thin-stroke band lift） ========== */
/* 缺陷B（度量基线 out/weight_metric.json）：γ1.4 档下小字号拉丁细笔
 * （斜笔/弧笔）仍偏浅——标题栏同字号拉丁/汉字墨浓差 W1=8.1（拉丁
 * 58.3 对汉字 50.2），细笔直读表拉丁斜字均值 73.4 对汉字方框 3.4。
 * 逆混合定位（out/_revtmp_lowalpha_sim.py，对基准 shot 与全字库
 * dump 逐像素反查）：发浅质量集中在覆盖率 96~200 的"糊灰段"——细
 * 笔通体是该段，汉字实心芯（cov≥224）不受其苦。全域 γ 已在
 * 10366920 回撤（γ3.2→1.4：裙边与窄隙同步变黑=焊接/发糊源），故按
 * 上轮反馈只对中带 [LO,HI) 施加正弦平方包络的定点加深：LO 以下
 * （最浅裙边——灰雾/粘连敏感区）与 HI 以上（实心芯、网格对齐笔、
 * 描述行 0x80 墨芯）逐位不变；带内峰值 BOOST。
 * 定量（同仿真，B=24 档）：W1 8.1→7.2、拉丁/汉字均值比
 * 1.160→1.152、细笔直读表浓度差 70.0→65.9、描述行 mean 136→135/
 * std 18→16（U 门更绿）；LUT 最大持平段 3（cov≈165，luma≈45 的近
 * 黑环，与 γ 曲线自身在 cov≥100 的既有持平尺度同量级），无倒挂。注：单调曲
 * 线下拉丁/汉字均值近乎平行移动，W1 减半唯有全域固化（禁用方向）
 * 可达——本档是"不动裙边与实心芯"约束下的最优带内档。
 * 旋钮落在本文件（XGuiConfig.h/XFont_config.h 本轮禁改）：BOOST=0
 * 逐位恢复未加提升的曲线，与 γ10 恒等档组合即完整回退。提升只作
 * 用于 painter 混合端共享 LUT（轮廓 SW-AA 与点阵 AA 两路）；内核 5
 * 份 glyphMaskSpan（*_GLYPH_COVERAGE_GAMMA）按既有独立回退纪律不
 * 同步本提升，非预乘内核目标维持纯 γ。 */
#ifndef XPAINTER_TEXT_BAND_LO
#define XPAINTER_TEXT_BAND_LO 64
#endif
#ifndef XPAINTER_TEXT_BAND_HI
#define XPAINTER_TEXT_BAND_HI 224
#endif
#ifndef XPAINTER_TEXT_BAND_BOOST
#define XPAINTER_TEXT_BAND_BOOST 24
#endif

/* 细笔加深的 dpr 分档（2026-10-05 用户 125% 缩放观感反馈）：
 * 0 = dpr≤1（含无屏/无 XScreen 裁剪组合）：既有档 LO=64/HI=224/
 *     BOOST=24，逐位保持——dpr=1 字形无骑行行，带下缘下探会误伤
 *     真裙边（发糊敏感区，10366920 的 γ 回撤教训）；
 * 1 = 1.0<dpr<2.0（1.25/1.5 等分数缩放）：1px 设计笔画骑两行
 *     （100%+25% 覆盖），骑行行落既有带下缘之外、视觉偏细——带
 *     下缘下探 + 档位加大（用户诉求场景）；
 * 2 = dpr≥2：整倍缩放笔画落整行（2px 实芯），无骑行行，保持既有档。
 * 分档键（Qt68 对齐扫描 2026-11-12 P1 项整改，原为主屏 dpr）：改按
 * painter 状态 DPR（XPainterState::m_devicePixelRatio，effective
 * transform 末端折入）计算——骑行行分布由【本 painter 实际渲染密度】
 * 决定，与字形 DPR 纯缩放分支（painterMatrixUniformScale 准入）的
 * 键控口径同源；正常 widget 链状态 DPR==主屏 DPR，dpr=1 主屏场景
 * 逐位保持。原主屏口径在「离屏 image / 测试宿主 / 跨屏」组合下与
 * 状态 DPR 脱钩：离屏 image（dpr 标签≠主屏）会把主屏档错套到
 * 状态密度不同的字形上。无屏/测试宿主（状态 dpr 缺省 1.0）恒档 0。
 * 非 >1 的入参（含 NaN/非有限）一律档 0。 */
static int painterTextBoostBand(float stateDpr)
{
    if (!(stateDpr > 1.0f))
        return 0;
    return (stateDpr >= 2.0f) ? 2 : 1;
}

static const uint8_t* painterTextContrastLut(float stateDpr)
{
    int band = painterTextBoostBand(stateDpr);
    if (!g_textContrastLutReady || g_textContrastLutDprBand != band)
    {
        /* dpr 分档参数：档位语义见 painterTextBoostBand 注。LO/BOOST
         * 为运行期变量，XPAINTER_TEXT_BAND_* 宏仅作 dpr≤1 档缺省。 */
        int lo = XPAINTER_TEXT_BAND_LO;
        int hi = XPAINTER_TEXT_BAND_HI;
        int boost = XPAINTER_TEXT_BAND_BOOST;
        int gammaX10 = XFONT_TEXT_CONTRAST_GAMMA_X10;
        int c;
        if (band == 2)
        {
            /* [DPR 渲染层 2026-11-09 观感根修] dpr≥2 真设备像素档改中性
             * 曲线（γ=1.0、BOOST=0，LUT 恒等）：旧参数（γ1.8+BOOST24）
             * 是旧链「逻辑字形光栅化→NN 放大发灰」的补偿；DPR 层落地后
             * 字形本就在设备像素光栅（2px 实芯笔画 + 设备 ppem LIGHT
             * hinting），补偿前提消失，继续加深实测字面过粗发黑（模拟器
             * dpr=2 富文本页 2× 取证：红字/正文/列表项笔画明显重于预期，
             * emu_richtext_zoom.png）。对齐 Qt：hidpi 渲染无 stem
             * darkening/gamma 类加深。dpr=1 档（band0）维持 2026-10-10
             * 用户观感裁定逐位不动；band1（分数 dpr）待真机复核后定。 */
            lo = 0;
            hi = 255;
            boost = 0;
            gammaX10 = 10;
        }
        else if (band == 1)
        {
            /* 分数 dpr（1.25/1.5）：1px 设计笔画骑两行（100%+25%），
             * 骑行行覆盖率 ~25% 落在既有带下缘 64 之外（包络在 LO 处
             * 为零，仅加大 BOOST 照不到）——带下缘下探到 40 并加大
             * 档位。20px 字的间隙比 16px 宽，裙边发糊风险低于 dpr=1。
             * 第 2 轮（2026-10-05 125% 实窗调参）：BOOST 36→64——实测
             * 骑行行墨芯 luma≈91-99（cov≈97，α152）离纯黑一个档位，
             * 观感"发虚"主体即该层；64 档把 cov97 → α172（luma≈80）、
             * cov128 → α220（luma≈42）。已知代价（LUT 仿真）：包络顶
             * 段被防倒挂护栏钳平，cov≈150-225 共享 α233（持平段 76，
             * 远超 γ 曲线固有 ~3 尺度）——AA 肩部 cov≥150 全部读作近
             * 实墨（≈曲线式加粗 0.5px/缘），字腔收窄、密排字形有粘连
             * 风险，待捕获图目验；desc 行 0x80 墨芯（cov255→α128 定
             * 值）不受影响，仅肩部变深（仿真 desc_mean 131→130，门限
             * [110,145] 内裕量充足）。dpr=1 档不带此参数。
             * 第 3 轮（锚定口径继续收紧）：BOOST 64→80——r2 实测帧
             * (out/live125_r3.png) 灰雾残量 0.081 逐像素定位全部是
             * cov≈31-88 的文字 AA 肩缘（灰掩码目验
             * out/_r4_gray_mask_r3.png：红=灰肩缘沿笔画分布，按钮
             * 边框/实芯均已 <100）。80 档把 cov≥85 压入 <100（骑行
             * 行 luma99→~72，更"饱满"）；cov≤80 肩缘与 cov≤40 浅裙
             * 边受包络 LO=40 零锚定与低端小相位保护，仿真逐像素位移
             * ≤2 个 α 级——灰雾/粘连敏感区零扰动，字腔底（cov≤62，
             * luma≥134）不发黑；包络顶段持平区（cov145-244→α247）全
             * 部是 boost64 下已 α233/luma≈22 的近实芯像素，只加重不
             * 扩圈。仿真：nav 灰 0.081→0.073（该包络形状的结构下限，
             * 锚定口径 0.081≤min(离屏 0.111, 起点基线 0.0998) 已
             * pass）、desc_mean 128.7→126.9、cmdlink 0.981→0.999。 */
            lo = 40;
            boost = 80;
        }
        for (c = 0; c < 256; ++c)
        {
            double unit = (double)c / 255.0;
            double v = 255.0 * pow(unit, 10.0 / (double)gammaX10);
#if XPAINTER_TEXT_BAND_BOOST > 0 && \
    XPAINTER_TEXT_BAND_HI > XPAINTER_TEXT_BAND_LO
            /* 中带定点加深：sin² 包络在带中点达峰值 BOOST，LO/HI 两
             * 端为 0，与 γ 曲线 C1 衔接；LO 端导数亦为 0，裙边零扰动
             * （防发糊）。 */
            if (c >= lo && c < hi)
            {
                double phase = 3.14159265358979323846 *
                               (double)(c - lo) /
                               (double)(hi - lo);
                double s = sin(phase);
                v += (double)boost * s * s;
            }
#endif
            g_textContrastLut[c] = (uint8_t)(v + 0.5);
        }
        g_textContrastLut[0] = 0;
        g_textContrastLut[255] = 255;
#if XPAINTER_TEXT_BAND_BOOST > 0 && \
    XPAINTER_TEXT_BAND_HI > XPAINTER_TEXT_BAND_LO
        /* 防倒挂护栏（非严格单调）：调大 BOOST 后包络下降段斜率可能
         * 超过 γ 曲线斜率，出现"覆盖率更高反而更浅"的局部倒挂——AA
         * 会沿笔画走向抖动。此处只把回退点抬回前值（允许多个覆盖率
         * 共享同一 alpha 的持平段，禁止下降），当前档经仿真验证不触
         * 发（最大持平段 3，与 γ 曲线自身在 cov≥100 的固有持平尺度
         * 同量级）。 */
        for (c = 1; c < 255; ++c)
        {
            if (g_textContrastLut[c] < g_textContrastLut[c - 1])
                g_textContrastLut[c] = g_textContrastLut[c - 1];
        }
#endif
        g_textContrastLutReady = true;
        g_textContrastLutDprBand = band;
    }
    return g_textContrastLut;
}

#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
static bool painterPathDraw(XPainter* self, const XPainterPath* path,
                            bool fill, bool stroke, float offsetX,
                            float offsetY);
static int painterOutlineGlyphAdvance(const XFont* font, uint32_t cp,
                                      const PainterBitmapFontTable* table,
                                      float scale);
static bool painterDrawOutlineGlyph(XPainter* painter, int x, int baselineY,
                                    uint32_t cp, uint32_t color, float scale,
                                    XFontOutlineGlyphMetrics* outMetrics,
                                    XPainterPath* reusablePath);
static bool painterOutlineGlyphBuildable(const XFont* font, uint32_t cp,
                                         float scale);
static bool painterDrawOutlineGlyphSoftwareAA(XPainter* painter, int x,
                                              int baselineY, uint32_t cp,
                                              uint32_t color, float scale,
                                              XFontOutlineGlyphMetrics*
                                                  outMetrics);
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */
#if XPLATFORMINTEGRATION_ON && XGPU_ON && XFONT_OUTLINE_ON && XPAINTER_PATH_ON
/** @brief outline 字形 GPU 快速路径声明（定义见 XPAINTER_PATH_ON 段）。 */
static bool painterGpuDrawOutlineGlyph(XPainter* self, int x, int baselineY,
                                       uint32_t cp, uint32_t color, float scale,
                                       XFontOutlineGlyphMetrics* outMetrics);
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON && XFONT_OUTLINE_ON && XPAINTER_PATH_ON */

/* ========== 内部常量 ========== */

/** @brief 斜体合成倾斜系数（§8.0g11，对标 Qt 合成斜体：基线不动、顶部
 *         右移约 0.2 字高，右倾约 12~14°；Qt qfontengine 合成斜率
 *         0.5*ascent/height ≈ 0.2~0.25，取 0.22 折中）。 */
#define XPAINTER_SYNTHETIC_ITALIC_SHEAR 0.22f

/** @brief 状态栈初始容量。 */
enum { XPAINTER_STATE_INITIAL_CAPACITY = 8 };

/** @brief 角度转弧度换算系数。 */
#define XPAINTER_DEG_TO_RAD (3.14159265358979323846f / 180.0f)

/* ========== 内部工具函数 ========== */

/* GPU 裁剪态下的空实现：批量提交的失效点调用无需随编译开关重复
   守卫（完整构建下真实实现见下方 GPU 守卫区）。 */
#if !(XPLATFORMINTEGRATION_ON && XGPU_ON)
static inline void painterGpuBatchFlush(void) { }
#endif

/* 表面裁剪（surface clip）：paintTree 派发 paintEvent 前按脏区设置，
 * 控件内创建的 painter 经 begin_image 自动继承为初始裁剪；putPixel/
 * fillRect/blit 的独立判定防止 setClipRect(Replace) 逃逸。对齐 Qt
 * 绘制引擎的 systemClip（drawWidget → setSystemClip(toBePainted)）。
 * 绘制固定单线程，文件级状态即可。
 * 定义位置：GPU 守卫区之前——GPU 的 scissor 同步（painterGpuApplyStateClip）
 * 同样消费该状态（GPU 侧此前只取 painter 状态裁剪，脏区外的笔画会多画，
 * 2026-11-01 订正）。 */
static XRect g_surfaceClipRect;
static XImage* g_surfaceClipImage;
static int g_surfaceClipActive = 0;

#if XPLATFORMINTEGRATION_ON && XGPU_ON

/* ==================== painter CPU 侧分段计时（XGPU_PAINTER_PROF=1） ==================== */
/* 终波量化工具：GPU 增量 p0 1.111ms/帧中 ~1.08ms（97%）残差归因——
   SW 同内容 paintTree 本体 0.107ms，差异全在 painter 的 GPU 分支。
   分段口径（与 XGpuRenderBackend.c 的 XGPU_PROF 逐原语口径互补）：
     begin/end   = 每控件 painter 构造（begin_image GPU 分支：会话获取/
                   帧复用判定/暂存画布整幅清零）与析构（endFrame 收口）；
     clip        = ApplyStateClip（状态裁剪→scissor 同步，含驱动调用）；
     route       = 软件局部提交入口（painterGpuSubmitSoftwareCommandRect）
                   的命令路由判定 + 批 setup + 脏区累计（不含 drawCommand
                   本体，画布软件光栅单列 batchDraw）；
     batchDraw   = 批内命令的软件光栅重入（暂存画布直写）；
     flush       = painterGpuBatchFlush 失效点提交（drawImageRegion 上传 +
                   脏行清零）——对应「每帧 flush_quads 次数」头号嫌疑；
     text        = XPainter_drawText GPU 分支全程（总口径，内含 clip/
                   flush/atlas 子段，求和不互斥）；
     glyphLoad   = 点阵字形每字符加载（XFontFace_loadBitmapGlyph_base +
                   XFontFace_info_base，图集命中时位图拷贝为纯浪费）；
     atlas       = 每字形图集查找 glyphAtlasContains 调用点（backend 侧
                   线性扫 O(条目数)，上限 8192 条）。
   对齐 xgpu_prof_requested 先例：进程内缓存环境开关；5s 窗口 stderr
   一条汇总（tick 挂 painterGpuEndFrame，每 GPU painter 收口检查一次）。 */

/* 诊断/契约闸的文件级缓存（2026-11-23）：以下各闸在**每个绘制原语**
   热路径被查询（采样 `xgpu_sync_readback_if_requested` 0.8% +
   `xgpu_prof_requested` 0.3% + `xgpu_sync_requested` 0.3% + … ≈1.4% 总
   CPU；它们都是「读一次环境变量后不变」的开关，原实现是每原语一次
   函数调用 + 函数内静态判定）。改为文件级 int：热路径一条 load+test，
   冷路径（首读/诊断 live 模式）走 out-of-line 慢函数，语义逐项不变。 */
static int g_xpainterProfOn = -1;   /* XGPU_PAINTER_PROF */
static int g_painterSyncOn = -1;    /* XGUI_GPU_SYNC（painter 侧 "0"=关） */
static int g_gpuSyncOn = -1;        /* XGUI_GPU_SYNC（readback 侧，非空=开） */
static int g_xgpuEnvCacheOn = -1;   /* XGPU_ENV_CACHE */

static bool xpainterProfReadSlow(void)
{
    const char* value = XSystem_environment("XGPU_PAINTER_PROF");
    return value && *value && !(value[0] == '0' && value[1] == 0);
}

/** @brief XGPU_PAINTER_PROF 环境开关（进程内缓存，"0"=关）。 */
static __inline bool xpainter_prof_requested(void)
{
    if (g_xpainterProfOn < 0)
        g_xpainterProfOn = xpainterProfReadSlow() ? 1 : 0;
    return g_xpainterProfOn != 0;
}

/** @brief 当前 ns 时钟（XGPU_PAINTER_PROF 分段分辨率需求）。 */
static uint64_t xpainter_prof_now_ns(void)
{
    return XDateTime_currentNSecsSinceEpoch();
}

/** @brief 逐段计数器（ns 累计 + 次数）。 */
static struct XPainterProf
{
    uint64_t m_beginNs;        /**< begin_image GPU 分支累计。 */
    uint32_t m_beginCount;     /**< begin 次数（≈每控件 painter 数）。 */
    uint64_t m_endNs;          /**< painterGpuEndFrame 累计。 */
    uint32_t m_endCount;       /**< end 次数。 */
    uint64_t m_clipNs;         /**< ApplyStateClip 累计（成功路径）。 */
    uint32_t m_clipCount;      /**< ApplyStateClip 成功次数。 */
    uint64_t m_routeNs;        /**< 软件命令路由判定+批 setup+脏区累计。 */
    uint32_t m_routeCount;     /**< 软件局部提交批路径次数。 */
    uint64_t m_batchDrawNs;    /**< 批内软件光栅重入累计。 */
    uint32_t m_batchDrawCount; /**< 批内命令数。 */
    uint64_t m_flushNs;        /**< 冲批（上传+清行）累计。 */
    uint32_t m_flushCount;     /**< 冲批次数（≈每帧 flush_quads 数）。 */
    uint64_t m_textNs;         /**< drawText GPU 分支全程（总口径）。 */
    uint32_t m_textCount;      /**< drawText GPU 分支次数。 */
    uint64_t m_glyphLoadNs;    /**< 点阵字形每字符加载累计。 */
    uint32_t m_glyphLoadCount; /**< 字形加载次数（字符数）。 */
    uint64_t m_atlasNs;        /**< 图集查找调用点累计。 */
    uint32_t m_atlasCount;     /**< 图集查找次数（未命中备忘的字符数）。 */
    uint32_t m_atlasMemoHits;  /**< 备忘索引命中次数（省掉的线性扫）。 */
    uint32_t m_alphaBitmapCount; /**< AA 覆盖图 GPU 提交次数（CPU 光栅）。 */
    uint32_t m_abLine;          /**< 其中来自 AA 线条（覆盖率四边形）。 */
    uint32_t m_abFill;          /**< 其中来自任意路径/多边形填充。 */
    /* batchDraw escape mix (counts only, 2026-09-28): which primitive
       families fall into the software local submit, so the next
       collection can attribute the batchDraw segment. */
    uint32_t m_bdFillRect;     /**< fillRect escapes (post fast paths). */
    uint32_t m_bdImage;        /**< drawImage / drawImageRect escapes. */
    uint32_t m_bdPoly;         /**< filled polygon escapes. */
    uint32_t m_bdLine;         /**< device line escapes (AA etc.). */
    uint32_t m_bdFillContours; /**< fillPath 轮廓画布重入次数。 */
    uint32_t m_bdPath;         /**< drawPath escapes. */
    uint32_t m_bdText;         /**< text escapes. */
    uint32_t m_bdOther;        /**< 未归类命令（归因用）。 */
    uint32_t m_spanOk;         /**< fillPath 跨距批成功次数。 */
    uint32_t m_spanFailSolid;  /**< fillPath 实色跨距批被拒次数。 */
    uint32_t m_spanFailGrad;   /**< fillPath 渐变跨距批被拒次数。 */
    uint32_t m_lineClipPath;   /**< 线 quad 判定遇路径裁剪次数。 */
    uint32_t m_lineMaskPass;   /**< 线 quad 包围盒掩码全满次数。 */
    uint32_t m_lineCanvasAxial;/**< 落画布的轴对齐线次数。 */
    uint32_t m_lineCanvasDiag; /**< 落画布的斜线次数。 */
    uint32_t m_lineCanvasPoint;/**< 落画布的点（零长度线）次数。 */
    uint64_t m_windowStartNs;  /**< 窗口起点（5s 聚合）。 */
    bool m_headerPrinted;      /**< 首行标题已打印。 */
} g_xpainterProf;

/** @brief 当前 AA 覆盖率提交族（0=路径/多边形填充，1=AA 线条四边形）。
 *  @details 仅归因用：AA 线条复用填充覆盖率通道（四点轮廓），提交点无
 *           法从参数区分；由 painterRaster_drawLineAntialiased 在其调用
 *           期间置 1。 */
static int g_xpainterCoverageFamily;

/** @brief 进程退出补打未满窗口（对齐 XGPU_PROF 的 atexit 收口先例）。 */
static int s_xpainterProfEmitAll;
static void xpainter_prof_atexit(void);

/** @brief 每 GPU painter 收口的 5s 窗口聚合输出（对齐
           xgpu_prof_frame_tick 先例）。 */
static void xpainter_prof_tick(void)
{
    uint64_t now;
    if (!xpainter_prof_requested()) return;
    if (!g_xpainterProf.m_headerPrinted)
    {
        XPrintf("[xpainter-prof] segments=begin/end/clip/route/"
                "batchDraw/flush/text/glyphLoad/atlas (ms 总量 & ms/次；"
                "text 内含 clip/flush/atlas 子段，求和不互斥)\n");
        g_xpainterProf.m_headerPrinted = true;
        g_xpainterProf.m_windowStartNs = xpainter_prof_now_ns();
        atexit(xpainter_prof_atexit);
        return;
    }
    now = xpainter_prof_now_ns();
    {
        /* 聚合窗口（XGPU_PAINTER_PROF_MS，缺省 5000，钳位 100~60000）：
           短命进程（产品客户端无人值守跑几秒、退出段又可能崩溃跳过
           atexit）用更短窗口取一行统计。 */
        static uint64_t winNs = 0;
        if (winNs == 0)
        {
            const char* v = XSystem_environment("XGPU_PAINTER_PROF_MS");
            int ms = 5000;
            if (v && *v)
            {
                int parsed = (int)XStrtol(v, NULL, 10);
                if (parsed > 0) ms = parsed;
            }
            if (ms < 100) ms = 100;
            if (ms > 60000) ms = 60000;
            winNs = (uint64_t)ms * 1000000u;
        }
        if (!s_xpainterProfEmitAll &&
            now - g_xpainterProf.m_windowStartNs < winNs)
            return;
    }
    {
        double secs = (double)(now - g_xpainterProf.m_windowStartNs) / 1e9;
#define XPAINTER_PROF_MS(ns, count) \
        ((count) ? (double)(ns) / 1e6 : 0.0)
#define XPAINTER_PROF_MS_PER(ns, count) \
        ((count) ? (double)(ns) / (double)(count) / 1e6 : 0.0)
        XPrintf(
                "[xpainter-prof] %.1fs begin=%u (%.3fms %.4f/次) "
                "end=%u (%.3fms %.4f/次) clip=%u (%.3fms %.4f/次) "
                "route=%u (%.3fms %.4f/次) batchDraw=%u (%.3fms %.4f/次) "
                "flush=%u (%.3fms %.4f/次) text=%u (%.3fms %.4f/次) "
                "glyphLoad=%u (%.3fms %.4f/次) atlas=%u (%.3fms %.4f/次) "
                "memoHit=%u bdFR=%u bdImg=%u bdPoly=%u bdLine=%u "
                "bdPath=%u bdText=%u bdOther=%u spanOk=%u spanFs=%u "
                "spanFg=%u bdFc=%u lCp=%u lMp=%u lCa=%u lCd=%u lCt=%u "
                "ab=%u abLine=%u abFill=%u\n",
                secs,
                g_xpainterProf.m_beginCount,
                XPAINTER_PROF_MS(g_xpainterProf.m_beginNs,
                                 g_xpainterProf.m_beginCount),
                XPAINTER_PROF_MS_PER(g_xpainterProf.m_beginNs,
                                     g_xpainterProf.m_beginCount),
                g_xpainterProf.m_endCount,
                XPAINTER_PROF_MS(g_xpainterProf.m_endNs,
                                 g_xpainterProf.m_endCount),
                XPAINTER_PROF_MS_PER(g_xpainterProf.m_endNs,
                                     g_xpainterProf.m_endCount),
                g_xpainterProf.m_clipCount,
                XPAINTER_PROF_MS(g_xpainterProf.m_clipNs,
                                 g_xpainterProf.m_clipCount),
                XPAINTER_PROF_MS_PER(g_xpainterProf.m_clipNs,
                                     g_xpainterProf.m_clipCount),
                g_xpainterProf.m_routeCount,
                XPAINTER_PROF_MS(g_xpainterProf.m_routeNs,
                                 g_xpainterProf.m_routeCount),
                XPAINTER_PROF_MS_PER(g_xpainterProf.m_routeNs,
                                     g_xpainterProf.m_routeCount),
                g_xpainterProf.m_batchDrawCount,
                XPAINTER_PROF_MS(g_xpainterProf.m_batchDrawNs,
                                 g_xpainterProf.m_batchDrawCount),
                XPAINTER_PROF_MS_PER(g_xpainterProf.m_batchDrawNs,
                                     g_xpainterProf.m_batchDrawCount),
                g_xpainterProf.m_flushCount,
                XPAINTER_PROF_MS(g_xpainterProf.m_flushNs,
                                 g_xpainterProf.m_flushCount),
                XPAINTER_PROF_MS_PER(g_xpainterProf.m_flushNs,
                                     g_xpainterProf.m_flushCount),
                g_xpainterProf.m_textCount,
                XPAINTER_PROF_MS(g_xpainterProf.m_textNs,
                                 g_xpainterProf.m_textCount),
                XPAINTER_PROF_MS_PER(g_xpainterProf.m_textNs,
                                     g_xpainterProf.m_textCount),
                g_xpainterProf.m_glyphLoadCount,
                XPAINTER_PROF_MS(g_xpainterProf.m_glyphLoadNs,
                                 g_xpainterProf.m_glyphLoadCount),
                XPAINTER_PROF_MS_PER(g_xpainterProf.m_glyphLoadNs,
                                     g_xpainterProf.m_glyphLoadCount),
                g_xpainterProf.m_atlasCount,
                XPAINTER_PROF_MS(g_xpainterProf.m_atlasNs,
                                 g_xpainterProf.m_atlasCount),
                XPAINTER_PROF_MS_PER(g_xpainterProf.m_atlasNs,
                                     g_xpainterProf.m_atlasCount),
                g_xpainterProf.m_atlasMemoHits,
                g_xpainterProf.m_bdFillRect,
                g_xpainterProf.m_bdImage,
                g_xpainterProf.m_bdPoly,
                g_xpainterProf.m_bdLine,
                g_xpainterProf.m_bdPath,
                g_xpainterProf.m_bdText,
                g_xpainterProf.m_bdOther,
                g_xpainterProf.m_spanOk,
                g_xpainterProf.m_spanFailSolid,
                g_xpainterProf.m_spanFailGrad,
                g_xpainterProf.m_bdFillContours,
                g_xpainterProf.m_lineClipPath,
                g_xpainterProf.m_lineMaskPass,
                g_xpainterProf.m_lineCanvasAxial,
                g_xpainterProf.m_lineCanvasDiag,
                g_xpainterProf.m_lineCanvasPoint,
                g_xpainterProf.m_alphaBitmapCount,
                g_xpainterProf.m_abLine,
                g_xpainterProf.m_abFill);
#undef XPAINTER_PROF_MS
#undef XPAINTER_PROF_MS_PER
        g_xpainterProf.m_beginNs = 0;
        g_xpainterProf.m_beginCount = 0;
        g_xpainterProf.m_endNs = 0;
        g_xpainterProf.m_endCount = 0;
        g_xpainterProf.m_clipNs = 0;
        g_xpainterProf.m_clipCount = 0;
        g_xpainterProf.m_routeNs = 0;
        g_xpainterProf.m_routeCount = 0;
        g_xpainterProf.m_batchDrawNs = 0;
        g_xpainterProf.m_batchDrawCount = 0;
        g_xpainterProf.m_flushNs = 0;
        g_xpainterProf.m_flushCount = 0;
        g_xpainterProf.m_textNs = 0;
        g_xpainterProf.m_textCount = 0;
        g_xpainterProf.m_glyphLoadNs = 0;
        g_xpainterProf.m_glyphLoadCount = 0;
        g_xpainterProf.m_atlasNs = 0;
        g_xpainterProf.m_atlasCount = 0;
        g_xpainterProf.m_atlasMemoHits = 0;
        g_xpainterProf.m_alphaBitmapCount = 0;
        g_xpainterProf.m_abLine = 0;
        g_xpainterProf.m_abFill = 0;
        g_xpainterProf.m_bdFillRect = 0;
        g_xpainterProf.m_bdImage = 0;
        g_xpainterProf.m_bdPoly = 0;
        g_xpainterProf.m_bdLine = 0;
        g_xpainterProf.m_bdPath = 0;
        g_xpainterProf.m_bdText = 0;
        g_xpainterProf.m_bdOther = 0;
        g_xpainterProf.m_bdFillContours = 0;
        g_xpainterProf.m_lineClipPath = 0;
        g_xpainterProf.m_lineMaskPass = 0;
        g_xpainterProf.m_lineCanvasAxial = 0;
        g_xpainterProf.m_lineCanvasDiag = 0;
        g_xpainterProf.m_lineCanvasPoint = 0;
        g_xpainterProf.m_spanOk = 0;
        g_xpainterProf.m_spanFailSolid = 0;
        g_xpainterProf.m_spanFailGrad = 0;
        g_xpainterProf.m_windowStartNs = now;
        s_xpainterProfEmitAll = 0;
    }
}

static void xpainter_prof_atexit(void)
{
    if (!g_xpainterProf.m_headerPrinted) return;
    /* 只有自上次窗口以来确有绘制活动才补打（避免空进程多一行 0 统计）。 */
    if (g_xpainterProf.m_beginCount == 0 && g_xpainterProf.m_endCount == 0)
        return;
    s_xpainterProfEmitAll = 1;
    xpainter_prof_tick();
}

/** @brief 进程级共享 GPU 光栅会话（尺寸不符时重建；创建失败后不再尝试）。 */
static XGpuRenderBackend* g_xgpuRenderSession = NULL;
static bool g_xgpuRenderProbeFailed = false;
static bool g_xgpuRenderAtExitRegistered = false;
static bool g_xgpuRenderSessionInUse = false;
/* [死码清理] g_xgpuRenderMode 随唯一读者 painterGpuRequested 一并删除
 * （后端选择由 XGpuRenderBackend_requested 读取同一环境变量，勿双份）。 */

/* ========== 局部提交批量化（直通重构方向 A 首步；2026-09-24 脏区化） ========== */
/* 连续「无快速路径」命令共享一张全帧透明暂存画布：批内各命令由软件
   光栅直接画在暂存画布上（画布透明底、只含本批输出），失效点一次
   「脏区 SourceOver 混合提交」回 FBO——不再做批首 FBO 快照（省 3.2ms/
   次全帧读回），脏区通道（drawImageRegion 增量上传）不可用时回退整幅
   SourceOver 提交（正确性不变，带宽较差）。语义依据 Porter-Duff Over
   结合律：批内命令两两 SourceOver → （S2 over S1）over D ≡ 逐命令直绘。
   目标依赖命令（RasterOp/非 SourceOver 合成，快照不可省）冲批后走原
   逐命令 legacy 路径。XGUI_GPU_SYNC=1 调试口径不变。 */
static XPainter* g_gpuBatchPainter = NULL; /**< 批内待提交命令属主。 */
static XGpuRenderBackend* g_gpuBatchBackend = NULL; /**< 批首会话（防串会话提交）。 */
static XImage g_gpuBatchCanvas;              /**< 持久全帧透明暂存画布（ARGB32）。 */
static bool g_gpuBatchCanvasInited = false;  /**< 暂存画布已 init。 */
static bool g_gpuBatchActive = false;        /**< 存在待提交批。 */
static XRect g_gpuBatchDirty;                /**< 批内写入外接矩形（画布坐标）。 */
static bool g_gpuBatchHasDirty = false;      /**< 本批是否已有写入。 */
/* Transparent-ledger: canvas is provably all-transparent while true.
   Set true at init fillRect / clear_all / flush row-clears / explicit
   full clears; set false when a batch activates (writes may follow).
   Software raster writes stay inside the clip bounding box (+8px AA
   pad cleared full-width at flush, promoted default since 09-27), so
   every flush restores all-transparency and the per-frame full-canvas
   memset in begin_image (1.92MB, prof begin=0.45ms ~= 70% wall on the
   gpu tab benchmark) is redundant while this flag holds. */
static bool g_gpuBatchCanvasTransparent = true;
/* 画布尺寸镜像：暂存画布建时就等于后端尺寸（init/rebuild 单点写入），
   route 每命令的脏区钳位不再逐次跨编译单元调 XGpuRenderBackend_width/
   height（4 次函数调用/命令；XGPU_BATCH_DIMS_CACHE=0 回退实时读取）。 */
static int g_gpuBatchCanvasW = 0;            /**< 暂存画布宽（=后端宽）。 */
static int g_gpuBatchCanvasH = 0;            /**< 暂存画布高（=后端高）。 */
static uint8_t* g_gpuBatchClearBits = NULL;  /**< 行清缓存基址（随 init/deinit 同步）。 */
static int g_gpuBatchClearBpl = 0;           /**< 行清缓存行距（同上）。 */

/** @brief XGPU_BATCH_DIMS_CACHE 环境开关（默认开；"0"=回退每命令实时
 *         读后端尺寸 getter 的旧行为）。 */
static bool xgpu_batch_dims_cache_enabled(void)
{
    static int enabled = -1;
    if (enabled < 0)
    {
        const char* value = XSystem_environment("XGPU_BATCH_DIMS_CACHE");
        enabled = !(value && *value && value[0] == '0' && value[1] == 0);
    }
    return enabled != 0;
}

/** @brief 批内记账取画布宽/高：默认走镜像（route 每命令脏区钳位原为
 *         4 次跨编译单元 getter 调用），镜像未建或开关关闭回退实时读
 *         ——取值与旧路径恒等（画布即按后端尺寸创建）。 */
static int xgpu_batch_canvas_width(XGpuRenderBackend* backend)
{
    if (xgpu_batch_dims_cache_enabled() && g_gpuBatchCanvasW > 0)
        return g_gpuBatchCanvasW;
    return XGpuRenderBackend_width(backend);
}

static int xgpu_batch_canvas_height(XGpuRenderBackend* backend)
{
    if (xgpu_batch_dims_cache_enabled() && g_gpuBatchCanvasH > 0)
        return g_gpuBatchCanvasH;
    return XGpuRenderBackend_height(backend);
}

/** @brief 批后清画布脏区行：下批从透明起步（画布其余部分保持透明）。
 *  @note  夜六起清步行/列各外扩 XGPU_CANVAS_CLEAR_PAD=8px：脏区记账
 *         对「抗锯齿渗出」类亚像素写入天然少记（字形边缘/AA 灰阶），
 *         外扩带把渗出清进本批提交周期，替代旧「begin 段整幅 memset」
 *         安全网（1.92MB×每 painter begin，prof begin=0.43ms/次实证
 *         占增量帧 80%——移到 flush 的 bbox 级成本后该开销归零）。
 *
 *  P0 拖动残影修复（2026-09-27 夜八）：列窗清（[x0-8,x1+8)）对「行带
 *  内、列窗外」的逃逸写入不设防——keep-open 下 begin 无清零，此类
 *  墨迹跨批存活，后被覆盖同行的后续批 commit 进 FBO，即 y≈330 横向
 *  残影带与 FPS 面板错位文本实锤（A/B 实证：XGPU_CANVAS_BEGIN_CLEAR=1
 *  与 XGPU_CLEAR_ROWS_FULL=1 各自单独消除残影）。修复：外扩行带保持
 *  不变（行集与旧行为逐位一致，成本仍 O(行数×宽)），行带内恢复整宽
 *  memset——把「本批行带上的一切墨迹」在本提交周期内清干净，等价于
 *  旧行为（XGPU_CLEAR_ROWS_FULL 诊断口径）转正为默认。XGPU_CANVAS_
 *  TRACE_CLEAR=0 回退列窗清旧行为（逐位）。 */
/* flush 段削减开关（XGPU_FLUSH_LEAN，缺省=开；"0"=逐位回退）。
 * @details 夜七 E-F 路：域=painterGpuBatchFlush 每冲批的「外扩清钳位
 *           重算 + 逐行越界判定」（见 xgpu_batch_canvas_clear_rows）与
 *           驱动侧 UNPACK 像素解包状态机重复调用（XGpuRenderDriver_gl.c
 *           xgld_set_unpack_* 助手）。冲批是每帧高频路径，回退/对照需
 *           与 end 段开关解耦，独立成族。定义先于调用点（C 隐式声明
 *           会与 bool 返回型冲突成 C2371）。 */
static bool xgpu_flush_lean_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_FLUSH_LEAN");
        requested = !(value && *value &&
                      !(value[0] == '0' && value[1] == 0));
    }
    return requested != 0;
}

/** @brief XGPU_BEGIN_CLEAR_SAFE env switch (strict "1" = restore the old
 *         per-frame full-canvas memset in begin_image's depth 0->1 branch).
 *  @details Default off: the flush-point row clears (full-width rows +-
 *         8px, promoted default) already restore all-transparency over
 *         everything a batch wrote, so while the transparent ledger holds
 *         the begin-time memset only re-clears already-clear pixels.
 *         Set "1" for the bitwise legacy behavior (unconditional clear). */
static bool xgpu_begin_clear_safe_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_BEGIN_CLEAR_SAFE");
        requested = value && value[0] == '1' && value[1] == '\0'
                        ? 1 : 0;
    }
    return requested != 0;
}

/** @brief XGPU_FILLRECT_MULTI env switch (default on; "0" = fall back).
 *  @details Gates the pixel-exact opaque fillRect fast paths added at
 *           painterRaster_fillRect's GPU branch (empty-clip no-op and
 *           multi-rect region decomposition). "0" sends every rejected
 *           clip case back to the software local submit (legacy). */
static bool xgpu_fillrect_multi_enabled(void)
{
    static int enabled = -1;
    if (enabled < 0)
    {
        const char* value = XSystem_environment("XGPU_FILLRECT_MULTI");
        enabled = !(value && *value && value[0] == '0' && value[1] == 0);
    }
    return enabled != 0;
}

static void xgpu_batch_canvas_clear_rows(void)
{
    uint8_t* bits;
    int bpl;
    int y;
    int y0;
    int y1;
    static int fullRowMode = -1; /* -1 未读环境；1=旧行为（整宽清）诊断开关。 */
    static int traceClear = -1;  /* -1 未读环境；0=列窗清旧行为（回退开关）。 */
    int x0;
    int x1;
    int cw;
    int ch;
    bool leanBounds;
    if (!g_gpuBatchCanvasInited || !g_gpuBatchHasDirty) return;
    leanBounds = xgpu_flush_lean_requested();
    if (leanBounds && g_gpuBatchClearBits)
    {
        /* XGPU_FLUSH_LEAN：行清四参走 init 点缓存（同点更新同点失效），
           每冲批省 4 次跨编译单元 getter；空/关回退 else 实时读（同值）。 */
        bits = g_gpuBatchClearBits;
        bpl = g_gpuBatchClearBpl;
        cw = g_gpuBatchCanvasW;
        ch = g_gpuBatchCanvasH;
    }
    else
    {
        bits = XImage_bits(&g_gpuBatchCanvas);
        bpl = XImage_bytesPerLine(&g_gpuBatchCanvas);
        cw = XImage_width(&g_gpuBatchCanvas);
        ch = leanBounds ? XImage_height(&g_gpuBatchCanvas) : 0;
    }
    if (!bits || bpl < cw * 4) return;
    if (traceClear < 0)
    {
        /* XGPU_CANVAS_TRACE_CLEAR=0 回退列窗清旧行为（缺省=行带整宽清，
           P0 拖动残影修复，见函数头注）。 */
        const char* tc = XSystem_environment("XGPU_CANVAS_TRACE_CLEAR");
        traceClear = tc && *tc && tc[0] == '0' && tc[1] == 0 ? 0 : 1;
    }
    if (fullRowMode < 0)
    {
        /* XGPU_CLEAR_ROWS_FULL=1 回退旧行为（每脏行整宽 memset，诊断用）。 */
        const char* fr = XSystem_environment("XGPU_CLEAR_ROWS_FULL");
        fullRowMode = fr && *fr && !(fr[0] == '0' && fr[1] == 0) ? 1 : 0;
    }
    x0 = g_gpuBatchDirty.x < 0 ? 0 : g_gpuBatchDirty.x;
    x1 = g_gpuBatchDirty.x + g_gpuBatchDirty.width;
    if (x1 > cw) x1 = cw;
    /* 夜六：AA 渗出带外扩（±8px，钳位到画布）。 */
    x0 -= 8;
    x1 += 8;
    if (x0 < 0) x0 = 0;
    if (x1 > cw) x1 = cw;
    /* 夜七 E-F 路（XGPU_FLUSH_LEAN）：外扩带钳位预计算——脏区由 route
       记账合并时已钳位于画布内（命令边界合并段 0≤x,y 且 x+w≤cw），
       行范围 ±8px 外扩后一次钳到 [0,ch)，行循环零 getter 零越界
       continue。旧路径每行一次 XImage_height extern 调用 + 越界行
       continue（≤16 行白付迭代 + 与行数等量的跨编译单元调用），属
       「每冲批重算钳位」；XGPU_FLUSH_LEAN=0 回退逐行守卫旧行为
       （ch 不读，清的行集合逐位相同）。 */
    y0 = g_gpuBatchDirty.y - 8;
    y1 = g_gpuBatchDirty.y + g_gpuBatchDirty.height + 8;
    if (leanBounds)
    {
        if (y0 < 0) y0 = 0;
        if (y1 > ch) y1 = ch;
    }
    for (y = y0;
         y < y1; ++y)
    {
        if (!leanBounds &&
            (y < 0 || y >= XImage_height(&g_gpuBatchCanvas)))
            continue;
        if (fullRowMode || traceClear)
        {
            /* 整宽清：traceClear=缺省修复（行带内一切墨迹本提交周期
               清净，列向逃逸写入不再跨批存活，见函数头注）；
               fullRowMode=旧诊断开关（与修复同宽，保留对照口径）。 */
            XMemset(bits + (size_t)y * (size_t)bpl, 0, (size_t)cw * 4u);
            continue;
        }
        if (x1 <= x0) break;
        /* P0-1（2026-09-25）：只清本批脏列 [x0,x1)——画布其余像素
           本来就应保持透明，整宽 memset 属白扫带宽（软件光栅写入
           恒被限在脏区内，见 painterGpuDrawCommand 的脏区累计）。
           XGPU_CANVAS_TRACE_CLEAR=0 回退到此列窗行为。 */
        XMemset(bits + (size_t)y * (size_t)bpl + (size_t)x0 * 4u, 0,
                (size_t)(x1 - x0) * 4u);
    }
}

/** @brief 批量暂存画布整幅清零并复位脏区（确定性安全网）。
 *  @note  旧行为里这个 memset 挂在 begin_image 的「深度 0→1」分支
 *         （每开一帧一次）；keep-open 下窗口帧不再关闭，若不补挂，
 *         「逃过脏区记录的写入」（字形边缘/内部直写等）会跨批残留
 *         ——QSS 盒模型中心像素污染实锤（2026-09-24）的成因类。故在
 *         begin_image 的嵌套复用分支同样整幅清零：旧行为每 painter
 *         begin 都开新帧都清，keep-open 后每 painter begin（复用）
 *         也清——清零节拍与旧行为逐点对齐，防线不弱化。画布未 init
 *         （纯快速路径页）时零开销直返。
 *  @note  [死码清理] 独立包装函数 xgpu_batch_canvas_clear_all 无人
 *         调用（清零调用点均内联展开于 begin_image 分支），已删除；
 *         上述清零节拍契约由 begin_image 各分支直接兑现。 */

/** @brief XGPU_CANVAS_BEGIN_CLEAR 环境开关（严格 "1"=恢复 begin 段
 *         整幅清零安全网；默认关——清洁职责在冲刷点 ±8px 外扩清）。 */
static bool xgpu_canvas_begin_clear_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_CANVAS_BEGIN_CLEAR");
        requested = value && value[0] == '1' && value[1] == '\0'
                        ? 1 : 0;
    }
    return requested != 0;
}

/** @brief end 段削减开关（XGPU_END_LEAN，缺省=开；"0"=逐位回退）。
 *  @details 夜七 E 路：域=painterGpuEndFrame 窗口直通收口分支——读回门
 *           与 keep-open 门各调一次 XGpuRenderBackend_isWindowMode（跨
 *           编译单元 extern 调用，同参必然同值），提升为单次局部缓存。
 *           与 L 路固定成本开关（FBO_PERSIST/STATE_CACHE/MAKECURRENT_
 *           ONCE/FRAME_KEEPOPEN/SESSION_RELEASE）正交：不改任何 GL
 *           调用序列与帧保持语义，仅省重复查询。 */
static bool xgpu_end_lean_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_END_LEAN");
        requested = !(value && *value &&
                      !(value[0] == '0' && value[1] == 0));
    }
    return requested != 0;
}

/* ==================== [quad-probe] drawLine 分路归因计数 ==================== */
/* XGPU_QUAD_PROF=1 启用（与 VK 驱动 [xvkl-quad] 同开关）：painterGpuEndFrame
   每帧输出一行 stderr——drawLine 各分路（轴向 quad/斜线 ext quad/斜线画布/
   斜线 AA）的进入次数与 quad 提交失败次数。用于判定斜线段在 painter 侧
   走了哪条通道、是否在 drawSolidQuad 处被拒。默认关：单次缓存 env 测试。 */
static struct XPainterQuadProf
{
    uint32_t m_axisQuad;      /**< 轴对齐 quad 快速路径提交次数。 */
    uint32_t m_axisQuadFalse; /**< 轴向 drawSolidQuad 返回 false 次数。 */
    uint32_t m_diagExt;       /**< 斜线 ext quad 分支进入次数。 */
    uint32_t m_diagExtFalse;  /**< 斜线 drawSolidQuad 返回 false 次数。 */
    uint32_t m_diagCanvas;    /**< 斜线段落入 drawLineCanvas 次数。 */
    uint32_t m_diagAa;        /**< 斜线段走 AA 光栅分支次数。 */
} g_xpainterQuadProf;

static int g_xpainterQuadProfOn = -1;   /* XGPU_QUAD_PROF */
static __inline bool xpainter_quad_prof_on(void)
{
    /* 逐线段/逐 quad 查询（每帧上万次）：文件级缓存 + 快路内联，
       见文件上方「诊断/契约闸的文件级缓存」说明。 */
    int on = g_xpainterQuadProfOn;
    if (on < 0)
    {
        const char* v = XSystem_environment("XGPU_QUAD_PROF");
        on = v && *v && !(v[0] == '0' && v[1] == 0) ? 1 : 0;
        g_xpainterQuadProfOn = on;
    }
    return on != 0;
}

/** @brief XGPU_ENV_CACHE 环境开关（默认开；"0"=回退逐次实时读取）。
 *  @details 帧率主攻（夜六）：XGUI_GPU_SYNC 门此前在 painterGpuSync-
 *           Requested 里每命令经 XSystem_environment→GetEnvironment-
 *           VariableA 实时读一次（route 每命令 1 次 + 各快速路径判定
 *           再 1 次；Win32 平台实现为真内核调用，见 XSystem_win32.c），
 *           环境变量在验收/回归流程均为进程启动前固定，文件内其余开关
 *           （XGPU_PAINTER_PROF/XGPU_GLYPH_HASH/XGPU_FASTPATH_EXT 等）
 *           也皆此口径——逐次读属白付的每命令重算。设 0 回退旧行为。 */
static bool xgpu_env_cache_read_slow(void)
{
    const char* value = XSystem_environment("XGPU_ENV_CACHE");
    return !(value && *value && value[0] == '0' && value[1] == 0);
}

static __inline bool xgpu_env_cache_enabled(void)
{
    if (g_xgpuEnvCacheOn < 0)
        g_xgpuEnvCacheOn = xgpu_env_cache_read_slow() ? 1 : 0;
    return g_xgpuEnvCacheOn != 0;
}

/** @brief 读取脏区通道禁用开关（XGPU_REGION_DISABLE；"0"=不禁用）。
 *  @details 原先内联在 painterGpuBatchFlush 每次冲批实时读环境——冲批
 *           是每帧高频路径（失效点/快速路径前置都会冲），与 SYNC 门同
 *           属「每命令/每冲批重算环境」的残差；经 XGPU_ENV_CACHE 统一
 *           缓存，设 0 回退逐次实时读取。 */
static bool xgpu_region_disable_requested(void)
{
    static int requested = -1;
    if (requested < 0 || !xgpu_env_cache_enabled())
    {
        const char* rd = XSystem_environment("XGPU_REGION_DISABLE");
        requested = rd && *rd && !(rd[0] == '0' && rd[1] == 0) ? 1 : 0;
    }
    return requested != 0;
}

/** @brief 提交待定批：清 scissor 后按脏区 SourceOver 混合提交回 FBO。
 *  @note  批内裁剪/合成已由软件光栅在透明画布上完成；提交用 SourceOver
 *         混合（画布脏区外透明像素对既有内容幂等），不再要求整幅覆盖。
 *         可重复调用，无待定批时直返。 */
static void painterGpuBatchFlushSlow(void)
{
    XRect dirty;
    uint64_t profT0;
    if (!g_gpuBatchActive) return;
    profT0 = xpainter_prof_requested() ? xpainter_prof_now_ns() : 0;
    g_gpuBatchActive = false;
    g_gpuBatchPainter = NULL;
    dirty = g_gpuBatchDirty;
    if (!g_gpuBatchBackend || !XGpuRenderBackend_isValid(g_gpuBatchBackend))
    {
        g_gpuBatchBackend = NULL;
        xgpu_batch_canvas_clear_rows();
        g_gpuBatchHasDirty = false;
        g_gpuBatchCanvasTransparent = true;
        return;
    }
    XGpuRenderBackend_setClipRect(g_gpuBatchBackend, NULL);
    if (g_gpuBatchHasDirty && dirty.width > 0 && dirty.height > 0)
    {
        /* 脏区通道（drawImageRegion 增量上传）优先；驱动未实现（如
           Vulkan 移植初期）回退整幅 SourceOver 提交。XGPU_REGION_
           DISABLE=1 可强制整幅通道（诊断用）。读取经 XGPU_ENV_CACHE
           缓存（原每次冲批实时 GetEnvironmentVariableA，白付内核调用）。 */
        bool regionDisabled = xgpu_region_disable_requested();
        if (regionDisabled ||
            !XGpuRenderBackend_drawImageRegion(
                g_gpuBatchBackend, &g_gpuBatchCanvas, dirty.x, dirty.y,
                dirty.width, dirty.height, dirty.x, dirty.y, 1.0f, true))
        {
            XGpuRenderBackend_drawImage(
                g_gpuBatchBackend, &g_gpuBatchCanvas, 0, 0,
                XImage_width(&g_gpuBatchCanvas),
                XImage_height(&g_gpuBatchCanvas), 1.0f, true);
        }
    }
    xgpu_batch_canvas_clear_rows();
    g_gpuBatchHasDirty = false;
    g_gpuBatchBackend = NULL;
    /* Row clears above restored all-transparency (or nothing was written
       since activation): begin_image may skip its full-canvas memset. */
    g_gpuBatchCanvasTransparent = true;
    if (xpainter_prof_requested())
    {
        g_xpainterProf.m_flushNs += xpainter_prof_now_ns() - profT0;
        ++g_xpainterProf.m_flushCount;
    }
}

/** @brief 待定批冲批（快路内联：无待定批时零函数调用）。 */
static __inline void painterGpuBatchFlush(void)
{
    if (g_gpuBatchActive) painterGpuBatchFlushSlow();
}

/**
 * @brief 读取「GPU 命令级同步读回」契约开关（XGUI_GPU_SYNC，"0"=关）。
 * @details 开启时 GPU 快速路径全部让位 legacy 局部提交并逐命令读回，
 *          服务既有"绘制后立即断言像素"的回归用例；像素契约口径不变，
 *          仅读取时机改为首读缓存（XGPU_ENV_CACHE=0 回退逐次实时读）。
 */
static bool painterGpuSyncReadSlow(void)
{
    const char* value = XSystem_environment("XGUI_GPU_SYNC");
    return value && *value && !(value[0] == '0' && value[1] == 0);
}

static __inline bool painterGpuSyncRequested(void)
{
    /* 帧率主攻（夜六）：本门在 route（每命令 1 次）与各快速路径判定
       （drawLine/fillRect 半透明/渐变）逐命令调用，原先每次都实时
       GetEnvironmentVariableA——真内核调用挂在每命令重算里。解析式
       逐字符不变（"0"=关），仅首次读后缓存；XGPU_ENV_CACHE=0 回退
       逐次实时读取（旧行为），XGUI_GPU_SYNC=1 调试契约不受影响。 */
    int on;
    if (!xgpu_env_cache_enabled())
        return painterGpuSyncReadSlow();
    on = g_painterSyncOn;
    if (on < 0)
    {
        on = painterGpuSyncReadSlow() ? 1 : 0;
        g_painterSyncOn = on;
    }
    return on != 0;
}

/**
 * @brief 读取斜线 quad 快速路径扩展开关（XGPU_FASTPATH_EXT，缺省开）。
 * @details 与 xgpu_flush_lean_requested 同解析式（缺省开；显式 "0"=关）。
 *          语义与代价（2026-11-01 RK3568 板端实测）：
 *          扩展路由把非轴
 *          对齐 SolidLine 硬边线段（椭圆描边 32 段折线、箭头、对角
 *          连线等命令族）从批量画布回退改经 drawSolidQuad 提交。
 *          画布回退路径的代价：斜线落进软件暂存画布后，与相邻直绘原语
 *          交错时**每命令触发一次暂存画布冲批上传**（5.3s 窗口 3610 次
 *          × ~0.73ms ≈ 2.6s），板端进程 CPU 因此是软件光栅的 2~4 倍
 *          （软件 3.8% 单核 vs GPU 默认 15.0%，四臂同批对照）；改走
 *          quad 后 diagCanvas 2613→0、CPU 15.0%→6.8%。
 *          代价：quad 是**硬边**光栅，与软件 Bresenham 覆盖非逐位一致
 *          （实测圆弧/按钮圆角出现锯齿）。后续由「Bresenham 覆盖图 →
 *          drawAlphaBitmap 直传」路径替换（与软件同源、逐像素一致）。
 *          回退口：XGPU_FASTPATH_EXT=0 恢复既有画布路径。
 */
static int g_painterFastPathExtOn = -1; /* XGPU_FASTPATH_EXT（缺省开） */
static __inline bool painterGpuFastPathExtRequested(void)
{
    /* 逐斜线段查询（缺省路径每次判定）：文件级缓存 + 快路内联。 */
    int on = g_painterFastPathExtOn;
    if (on < 0)
    {
        const char* value = XSystem_environment("XGPU_FASTPATH_EXT");
        /* 缺省开（2026-11-01 板端实测订正）：显式 "0"=关（回退画布路径）。
           与 xgpu_flush_lean_requested 同解析式（缺省开 / 显式 0 关）。 */
        on = !(value && *value && value[0] == '0' && value[1] == 0);
        g_painterFastPathExtOn = on;
    }
    return on != 0;
}

/* [死码清理] painterGpuRequested 及其私有助手 painterGpuTextEquals 均无
 * 调用点（GPU 运行时选择由 XGpuRenderBackend.c:409 读取同一组环境变量
 * XGUI_RENDER_BACKEND/XGPU_BACKEND），整组删除避免双份口径。 */

static void painterGpuSessionDestroyAtExit(void)
{
    if (g_xgpuRenderSession)
    {
        XGpuRenderBackend_destroy(g_xgpuRenderSession);
        g_xgpuRenderSession = NULL;
        g_xgpuRenderSessionInUse = false;
    }
}

/* 嵌套帧跟踪：同会话同目标的 painter 复用已开启的 GPU 帧（每控件
   paintEvent 各自 begin/end 是软件路径的零成本设计，GPU 直通下放大为
   每帧 ~45 对 FBO 绑定+状态复位——图表页实测成为框架级主开销之一）。 */
/* [逐窗会话 P4 2026-11-25] 帧簿记三全局改 16 槽表：按会话定位
   {backend,image,depth}。容量按「窗数」而非嵌套深度定。满则该窗退化
   为逐 painter 开关帧（纯性能，正确性不受影响——无槽会话的 end 走
   endFrame 分支自洽）。
   [2026-12-08 体检二十订正] 旧文「GL keep-open 条目常驻帧表直至窗销
   毁」是旧清槽判据（pressureHit 对 GL 恒假，见 P7 注）下的旧行为；
   体检十五把清槽判据换成 frameRecording 查询后，GL 操作表无
   frameRecording ⇒ 恒 false ⇒ 每次 closeWindowFrame（槽在且深度≤1）
   都清槽，GL keep-open 条目改为**逐 flush 瞬态**；VK 槽随驱动帧真实
   开放状态保持/清除（见 XPainter_closeWindowFrame 体检十五注）。 */
#define XPAINTER_GPU_FRAME_SLOTS 16
typedef struct XPainterGpuFrameSlot
{
    XGpuRenderBackend* backend; /**< 会话（借用；NULL=空槽）。 */
    XImage* image;              /**< 开帧目标图像（同会话同目标才嵌套复用）。 */
    int depth;                  /**< 嵌套深度（0=无开帧）。 */
} XPainterGpuFrameSlot;
static XPainterGpuFrameSlot
    g_gpuFrameSlots[XPAINTER_GPU_FRAME_SLOTS]; /**< 静态零初始化=全空。 */

/** @brief 按会话定位帧槽（O(16)；NULL/未开帧返回 NULL）。 */
static XPainterGpuFrameSlot* xpainter_frame_slot(
    const XGpuRenderBackend* backend)
{
    int i;
    if (!backend) return NULL;
    for (i = 0; i < XPAINTER_GPU_FRAME_SLOTS; ++i)
        if (g_gpuFrameSlots[i].backend == backend)
            return &g_gpuFrameSlots[i];
    return NULL;
}

/** @brief 按会话定位帧槽，无则占一个空槽（表满返回 NULL，P7 退化）。 */
static XPainterGpuFrameSlot* xpainter_frame_slot_acquire(
    XGpuRenderBackend* backend)
{
    int i;
    XPainterGpuFrameSlot* slot = xpainter_frame_slot(backend);
    if (slot) return slot;
    for (i = 0; i < XPAINTER_GPU_FRAME_SLOTS; ++i)
        if (g_gpuFrameSlots[i].backend == NULL &&
            g_gpuFrameSlots[i].depth == 0)
            return &g_gpuFrameSlots[i];
    return NULL;
}

/** @brief 清空帧槽（收口/降级清账）。 */
static void xpainter_frame_slot_clear(XPainterGpuFrameSlot* slot)
{
    if (slot)
    {
        slot->backend = NULL;
        slot->image = NULL;
        slot->depth = 0;
    }
}

/** @brief M8 谓词（表化）：任一开帧条目属 windowMode。 */
static bool xpainter_frame_any_window_mode_open(void)
{
    int i;
    for (i = 0; i < XPAINTER_GPU_FRAME_SLOTS; ++i)
        if (g_gpuFrameSlots[i].depth > 0 && g_gpuFrameSlots[i].backend &&
            XGpuRenderBackend_isWindowMode(g_gpuFrameSlots[i].backend))
            return true;
    return false;
}

bool XPainter_hasOpenFrame(const XGpuRenderBackend* backend)
{
    /* [逐窗会话 P3 2026-11-25] 帧表查（XGpuRenderBackend_releaseForWindow
       销毁判定双查之一）：会话仍被帧簿记引用时不得销毁（keep-open 条目
       悬挂 → 后续 painter 使用 UAF）。16 槽 O(16) 只读扫描。 */
    int i;
    if (!backend) return false;
    for (i = 0; i < XPAINTER_GPU_FRAME_SLOTS; ++i)
        if (g_gpuFrameSlots[i].backend == backend &&
            g_gpuFrameSlots[i].depth > 0)
            return true;
    return false;
}

void XPainter_forgetFrameSlots(const XGpuRenderBackend* backend)
{
    /* [逐窗会话 teardown 2026-11-26] 会话销毁即清其全部帧槽（P3 解耦的
       配对面）：否则 ① 槽内 backend 悬挂，slot 查找按地址比对/读
       windowMode 都是对已释放内存的 UAF；② 残留 windowMode=true 槽令
       M8/离屏候选永久判「窗口帧进行中」（离屏通道被封死）。keep-open
       常驻槽同清——会话已销毁，簿记无意义。由 XGpuRenderBackend_destroy
       统一调用，覆盖 release 立即销毁/acquire 陈旧销毁/shutdown 遍历。 */
    int i;
    if (!backend) return;
    for (i = 0; i < XPAINTER_GPU_FRAME_SLOTS; ++i)
        if (g_gpuFrameSlots[i].backend == backend)
        {
            g_gpuFrameSlots[i].backend = NULL;
            g_gpuFrameSlots[i].image = NULL;
            g_gpuFrameSlots[i].depth = 0;
        }
}

/**
 * @brief      读取「窗口直通帧保持开启」开关（XGPU_FRAME_KEEPOPEN，
 *             默认开；"0"=回退逐 painter 开/关帧旧行为）。
 * @details    夜三 5a（压派发数，归因文档 §5-1 最大杠杆）为什么需要它：
 *             上方深度计数只对「栈式嵌套」（外层 end 前有内层 begin）
 *             生效；paintTree 的每控件 painter 是「顺序 begin/end」，
 *             结束时深度恒为 1 → painterGpuEndFrame 走关闭分支
 *             （endFrame+解绑），下一个同目标 painter 被迫重新
 *             beginFrame。实测 p0（XGPU_P4LOG 探针）：每 flush 仅
 *             ~2.0 个 painter（210x50 脏区 1520 行/756 迭代），却付
 *             2.19 次 beginFrame/迭代（XGPU_PROF frames 8303 / 基准
 *             frames 3796）——每迭代多付 ~1.2 次 ~0.59ms 的会话级
 *             派发固定成本（GPU 增量 91-94% 池子，归因文档 §3）。
 *             开启后：窗口模式帧末不再 endFrame（FBO 内容本就持久，
 *             呈现链 readbackRect/present 前驱动侧已冲 quad 批，
 *             XGpuRenderDriver_gl.c 读回统一内核；下一次同会话同目标
 *             begin_image 经既有嵌套分支零成本复用）；离屏会话逐
 *             painter readback+endFrame 的像素契约不变。
 */
/** @brief M4-1 GPU 解析 AA 线段开关（XGPU_AA_LINE，**缺省 1=GPU**）。
 *  @details 打开后 AA 线条走驱动 drawAaLine（片元 fwidth 覆盖率羽化），
 *           不再产生 drawAlphaBitmap 上传（ab 归零）；像素与 CPU 4x4
 *           面积采样存在边缘量化差，按感知判据验收（门禁 2b 段已锁
 *           GL/VK 两条：平均墨量差 ≤1%、over8 ≤20%，且 AA 关闭基线
 *           必须逐位一致）。
 *           **2026-11-24 缺省翻正**：真实 HSF 客户端页面每帧有数百~数千
 *           条 AA 线段（主界面/数字量页 `ab` 达 4k~12k/5s）。缺省走
 *           CPU 覆盖率 + drawAlphaBitmap 上传时，VK 逐线上传要在每线
 *           结束/重开渲染通道（实测 ~0.4ms/线），数字量页整页重绘
 *           135ms（GL 12.9ms、软件 0.9ms）；开启 GPU AA 后 VK 1.4ms、
 *           GL 2.6ms，`ab` 降到 ~500（只剩路径裁剪等回退形态）。
 *           显式 XGPU_AA_LINE=0 可回退旧的 CPU 逐位路径。 */
static bool xpainter_gpu_aa_line_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_AA_LINE");
        requested = (value && *value && value[0] == '0' && value[1] == 0)
                        ? 0 : 1;
    }
    return requested != 0;
}

static bool xgpu_frame_keepopen_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_FRAME_KEEPOPEN");
        if (value && *value)
            requested = !(value[0] == '0' && value[1] == 0);
        else
        {
            /* [P1-GPU 唯一渲染器 2026-11-22] 缺省随上屏腿走：swap 腿
               （现默认）必须整页一帧——Vulkan 渲染直接进 swapchain 轮转
               图像，逐 painter 结束帧会让每次 present 只携带最后一个
               控件的碎片（实测截图 15KB vs 完整 70KB）；keep-open 让
               同一 UI 帧的所有 painter 复用同一帧，帧末由呈现链统一
               endFrame/present。
               当初默认关的两个前提已分别收敛：
                 ① 拖动残影：2026-09-27 夜八 P0 修复把「行带内整宽清」
                    转正为默认（见 xgpu_batch_canvas_clear_rows 头注，
                    XGPU_CLEAR_ROWS_FULL 诊断口径已并入缺省），
                    正是本开关等待的「修复键」；
                 ② 呈现链：present 缺省已翻转为 swap（FBO 换链），
                    CPU 侧不再依赖逐 painter 收口后的整幅回读。
               readback 上屏腿保持旧口径（逐 painter 收口），显式 =0/=1
               始终优先。交互拖动残影的自动化判据仍未建立（demo 的
               XGUI_DEMO_DRAG_PHASE 探针在截图路径下会隐藏 demo 顶层窗，
               产不出可比对画面）——出现残影时先置 =0 回退，再按
               XGUI_DEMO_DRAG_PHASE + fbdev 外部抓帧复核。 */
            const char* present = XSystem_environment("XGPU_PRESENT");
            bool swapPresent = !present || !*present ||
                               (present[0] == 's' && present[1] == 'w');
            requested = swapPresent ? 1 : 0;
        }
    }
    return requested != 0;
}

/* XGPU_SESSION_RELEASE 开关（缺省=开；"0"=恢复夜五重构后的占用标志
   滞留行为，仅诊断对照）：离屏帧收口时把进程级共享会话归还
   painterGpuSessionAcquire，后续离屏 painter 才能再次借到 GPU 会话。 */
static bool xgpu_session_release_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_SESSION_RELEASE");
        requested = !(value && *value &&
                      !(value[0] == '0' && value[1] == 0));
    }
    return requested != 0;
}

static XGpuRenderBackend* painterGpuSessionAcquire(int width, int height)
{
    /* [2026-12-07 实锅] 全局软件覆盖（requested()==false）⇒ 离屏会话也不
       建——override(false) 的契约是**整条渲染链**软件光栅，不是只挡窗口
       直通。此前只挡了 XWidget 的窗口腿，painter 照样建离屏 VK 会话逐帧
       GPU 光栅+读回（本机 trace 实证：--sw 下 90 帧 img=0 的离屏 begin）。
       真无 GPU 的环境由 g_xgpuRenderProbeFailed 兜底，不受影响。 */
    if (!XGpuRenderBackend_requested()) return NULL;
    if (g_xgpuRenderProbeFailed || width <= 0 || height <= 0) return NULL;
    /* One shared context cannot safely serve two active painters. */
    if (g_xgpuRenderSessionInUse) return NULL;
    if (g_xgpuRenderSession &&
        (XGpuRenderBackend_width(g_xgpuRenderSession) != width ||
         XGpuRenderBackend_height(g_xgpuRenderSession) != height))
    {
        XGpuRenderBackend_destroy(g_xgpuRenderSession);
        g_xgpuRenderSession = NULL;
    }
    if (!g_xgpuRenderSession)
    {
        g_xgpuRenderSession = XGpuRenderBackend_create(width, height);
        if (!g_xgpuRenderSession)
        {
            g_xgpuRenderProbeFailed = true; /* 无 GL 驱动：此后保持软件渲染。 */
            return NULL;
        }
        if (!g_xgpuRenderAtExitRegistered)
        {
            if (atexit(painterGpuSessionDestroyAtExit) == 0)
                g_xgpuRenderAtExitRegistered = true;
        }
    }
    return g_xgpuRenderSession;
}

/** @brief 当前 GPU 帧正常结束：离屏模式 readback 到 XImage；窗口直通模式
 *         内容保留在 FBO（由 XWidget_repaint/flush 阶段 presentToWindow
 *         上屏，无需读回）。嵌套 painter（同会话同目标）只递减深度。 */
static void painterGpuEndFrame(XPainter* self)
{
    uint64_t profT0;
    if (!self || !self->m_gpuActive) return;
    if (xpainter_quad_prof_on())
        XPrintf(
                "[xpainter-quad] axis=%u axisFalse=%u diagExt=%u "
                "diagExtFalse=%u diagCanvas=%u diagAa=%u\n",
                g_xpainterQuadProf.m_axisQuad,
                g_xpainterQuadProf.m_axisQuadFalse,
                g_xpainterQuadProf.m_diagExt,
                g_xpainterQuadProf.m_diagExtFalse,
                g_xpainterQuadProf.m_diagCanvas,
                g_xpainterQuadProf.m_diagAa);
    profT0 = xpainter_prof_requested() ? xpainter_prof_now_ns() : 0;
    /* XGPU_END_LEAN：批不活跃免空转调用冲刷——flush 首行同一判定直返
       无副作用；开关=0 保持无条件调用旧口径。 */
    if (g_gpuBatchActive || !xgpu_end_lean_requested())
        painterGpuBatchFlush(); /* 批量：先提交待定批，帧末读回/上屏才完整。 */
    if (self->m_gpuBackend)
    {
        XPainterGpuFrameSlot* slot =
            xpainter_frame_slot(self->m_gpuBackend);
        if (slot && slot->depth > 1)
        {
            /* 嵌套内层结束：帧保持开启（外层 painter 收口时统一
               readback/endFrame）。提前冲批不破坏顺序——批内容本就
               属于本帧更早的命令。会话占用标志保持（外层仍在用）。 */
            --slot->depth;
            g_xgpuRenderSessionInUse =
                !XGpuRenderBackend_isWindowMode(self->m_gpuBackend);
        }
        else
        {
            /* 夜七 E 路（XGPU_END_LEAN）：窗口模式判定提升为单次局部
               缓存——下方读回门与 keep-open 门同参各调一次
               XGpuRenderBackend_isWindowMode（backend 包装 + 跨编译单元
               extern 调用），m_gpuBackend 在本函数体内无人改写，同参必
               同值；窗口直通页每帧 2 次 end 各省 1 次 extern 调用。
               开关=0 时 keep-open 门保持独立第二次查询（逐位旧调用序
               列，A/B 对照口径），读回门取局部值与旧第一次调用同值。 */
            bool windowMode =
                XGpuRenderBackend_isWindowMode(self->m_gpuBackend);
            if (!windowMode)
                XGpuRenderBackend_readback(self->m_gpuBackend, self->m_image);
            /* keep-open（夜三 5a）：窗口直通帧保持开启——深度规整回 1
               并保留 activeBackend/activeImage，下一次同会话同目标
               begin_image 走嵌套复用分支（零 beginFrame）。正确性依据：
               窗口模式帧末本就不 readback（FBO 持久=可见性真相源），
               端点（呈现链 readbackRect/整帧 readback/present）在使用
               FBO 前均先冲 quad 批，帧开着读不到悬空内容；深度规整
               而非保留原值——顺序复用下深度在 1↔2 间振荡，外层收口
               （深度==1）正是保帧点。身份不符（跨会话恢复等异常路径）
               仍关闭，与旧行为同价（下一 painter 重开）。 */
            if (xgpu_frame_keepopen_requested() &&
                (xgpu_end_lean_requested()
                     ? windowMode
                     : XGpuRenderBackend_isWindowMode(self->m_gpuBackend)) &&
                slot && slot->image == self->m_image)
            {
                slot->depth = 1;
            }
            else
            {
                XGpuRenderBackend_endFrame(self->m_gpuBackend);
                xpainter_frame_slot_clear(slot);
            }
            /* 收口归还：painter end 后进程级共享离屏会话不再占用。
               夜五 keep-open 重构把五波前 end 路径的无条件清零
               （night-backup/XPainter.c painterGpuEndFrame 尾部）一并
               删去，滞留的占用标志令 painterGpuSessionAcquire 对后续
               一切离屏 painter 拒绝出借会话——gpu-test 冒烟 poly/line
               两会话 not gpu 加四条 degraded 整段回退软件（2026-09-26
               实锤）。窗口模式 begin 时该标志本即为 false（取
               !isWindowMode），此处赋值对直通链路零副作用；嵌套分支
               （depth>1，外层仍持有会话）不经此处，保持置位语义。 */
            if (xgpu_session_release_requested())
                g_xgpuRenderSessionInUse = false;
        }
    }
    self->m_gpuActive = false;
    if (xpainter_prof_requested())
    {
        g_xpainterProf.m_endNs += xpainter_prof_now_ns() - profT0;
        ++g_xpainterProf.m_endCount;
        xpainter_prof_tick(); /* 仅 prof 开时有事可做（首行判定直返），收进本块。 */
    }
}

void XPainter_closeWindowFrame(XGpuRenderBackend* gpuBackend)
{
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    static int pressurePct = -1;
    if (pressurePct < 0)
    {
        const char* value =
            XSystem_environment("XGPU_KEEPOPEN_VERTEX_PCT");
        int pct = 50; /* 缺省：半容量收口（单 flush 峰值 ~14%，留足余量）。 */
        if (value && *value)
        {
            int parsed = (int)XStrtol(value, NULL, 10);
            pct = parsed > 0 ? parsed : 0; /* 0=禁用压力收口。 */
        }
        pressurePct = pct;
    }
    /* 只在 flush 边界消费压力值：帧中途 endFrame 会丢掉本帧前半部分
       已画内容（窗口会话的 beginFrame 从"已呈现快照"恢复）。keep-open
       跨 flush 累积顶点，压力到阈值即在此安全点收口——endFrame 提交+
       呈现本帧完整内容，下一 flush 的首个 painter 重新 beginFrame
       （窗口持久目标保留内容）并复位顶点缓冲。 */
    {
        /* [逐窗会话 P4 2026-11-25] 参数化：只收本会话的帧条目（嵌套
           弹层帧与主窗帧互不串扰）。 */
        XPainterGpuFrameSlot* slot = xpainter_frame_slot(gpuBackend);
        bool windowMode = gpuBackend &&
            XGpuRenderBackend_isWindowMode(gpuBackend);
        bool pressureHit = windowMode && pressurePct > 0 && slot &&
            slot->depth <= 1 &&
            XGpuRenderBackend_framePressure(gpuBackend) >=
                (unsigned)pressurePct;
        /* [2026-11-23 根修] Vulkan 是显式帧对象后端：swapchain 的
           vkQueuePresentKHR 只在 EndFrame 内发生。presentToWindow 现在
           在该 UI 帧画完时收口（xvkl_present_to_window 内 endFrame），
           因此这里必须**同步清掉画家侧 keep-open 记账**——否则下一
           flush 的首个 painter 认为帧仍开着，走「零 beginFrame 嵌套
           复用」往已结束的录制缓冲写命令 ⇒ 全量落入软件回退。
           旧行为（只有顶点压力才收口）在整帧重绘下把 ~50 次全窗绘制
           累积进一帧：实测 beginFrame/present 仅 2.6 次/秒（屏幕
           2.6Hz）、每次 fence 等 22ms。GL 后端的 present 自带
           flush+swap（无帧对象），保持压力收口旧口径不变。 */
        /* [2026-12-08 体检十五·跳帧孤儿图] 清槽判据从「driverType==VK
           启发式」换成**驱动帧真实状态**（frameRecording 查询）：
           · 已收口帧（presentToWindow / 顶点压力 endFrame）⇒ 照旧清槽；
           · **未被任何腿收口的开放帧**（present 限频跳帧=提交腿整体
             跳过 / XGPU_PRESENT=readback 的 VK 腿 / 降级帧 swap 腿
             兜底）⇒ 槽**保持**，下一 flush 的 painter 走「零 beginFrame
             嵌套复用」继续画进同一开放帧，直到首个放行帧
             presentToWindow 收口（跳帧矩形已由限频闸并回 m_dirty 并
             重投 PAINT，re-paint 落进开放帧，内容收敛；顶点压力阈值
             是跨 flush 累积的安全阀）。
             旧判据把开放帧当已收口清槽 ⇒ 下一 painter 重开帧 ⇒
             begin_frame_impl 的「异常残留丢弃」腿把开放帧录制整帧废弃
             ——**已 acquire 未 present 的交换链图就此孤儿化**（Vulkan
             无归还通道，唯一归还途径是 present 它），每跳一帧烧一张；
             限频窗内连续跳 2~3 帧（IMMEDIATE 池 3~4 张）即耗尽轮转池
             ⇒ acquire 排队/超时 ⇒ 又喂大 stall 滚动均值。
           · GL 无帧对象（frameRecording 恒 false）⇒ 恒清槽，行为
             逐位不变。 */
        bool frameStillRecording =
            gpuBackend && XGpuRenderBackend_frameRecording(gpuBackend);
        if (gpuBackend && slot && slot->depth <= 1 &&
            (pressureHit || !frameStillRecording))
        {
            if (pressureHit)
                XGpuRenderBackend_endFrame(gpuBackend);
            xpainter_frame_slot_clear(slot);
            g_xgpuRenderSessionInUse = false;
        }
    }
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
    XGpuRenderBackend_endWindowFrame(); /* 只弹一个栈帧（P3）。 */
}

/** @brief GPU 会话遇到非快速路径命令：把已画 FBO 合并到目标 XImage 并
 *         降级为软件后端（命令顺序保持：已画 GPU 部分先读回，后续命令
 *         继续软件绘制在 m_image 上）。窗口直通模式下降级后本帧走
 *         BitBlt 上屏，故同样 readback 合并并标记 degraded。 */
static void painterGpuFallback(XPainter* self)
{
    if (!self || !self->m_gpuActive) return;
    painterGpuBatchFlush(); /* 批量：待定批先回 FBO，降级合并才不丢内容。 */
    if (self->m_gpuBackend)
    {
        XGpuRenderBackend_readback(self->m_gpuBackend, self->m_image);
        XGpuRenderBackend_endFrame(self->m_gpuBackend);
        /* [P1 双轨 2026-11-25] 降级置本会话（粘性最近值随写同步，begin
           门兼容读法不变）；不再写进程级全局。 */
        XGpuRenderBackend_setSessionDegraded(self->m_gpuBackend, true);
    }
    self->m_gpuActive = false;
    g_xgpuRenderSessionInUse = false;
    /* 只清本会话的帧账（嵌套他窗帧不受影响）。 */
    xpainter_frame_slot_clear(xpainter_frame_slot(self->m_gpuBackend));
}

#define XPAINTER_GPU_FALLBACK(self) painterGpuFallback(self)

/**
 * @brief      GPU 命令级同步读回（XGUI_GPU_SYNC=1 调试模式）。
 * @details    每个绘制原语提交后立即把 FBO 内容读回目标 XImage——GPU
 *             帧模型（帧末才可见）与既有"绘制后立即断言像素"的回归
 *             用例不兼容，该开关让 GPU 环境回归可行。默认关闭，开启时
 *             性能大幅下降（每命令一次 GPU->CPU 读回）。
 */
static __inline bool xgpu_sync_requested(void)
{
    int on = g_gpuSyncOn;
    if (on < 0)
    {
        const char* value = XSystem_environment("XGUI_GPU_SYNC");
        on = value && *value ? 1 : 0;
        g_gpuSyncOn = on;
    }
    return on != 0;
}

static __inline void xgpu_sync_readback_if_requested(XPainter* self)
{
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    /* [2026-11-23 性能] 开关判定前置：缺省关闭时只读一次静态缓存就返回，
       不再逐命令先解引用 self/m_gpuActive/m_gpuBackend/m_image（该函数
       在每个绘制原语尾部调用，实测 ~1% exe CPU）。谓词无副作用，换序
       不改语义。 */
    if (xgpu_sync_requested() && self && self->m_gpuActive &&
        self->m_gpuBackend && self->m_image)
        XGpuRenderBackend_readback(self->m_gpuBackend, self->m_image);
#else
    (void)self;
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
}

static bool painterRaster_drawLine(XPainter* self, int x1, int y1,
                                   int x2, int y2);
static bool painterRaster_drawLineDevice(XPainter* self, int x1, int y1,
                                         int x2, int y2,
                                         const XImageTransform* known);
#if XPAINTER_PATH_ON && XPAINTER_RENDERHINT_ON
/** @brief 线段抗锯齿光栅（定义在 painterFillContoursAntialiased 之后，
 *         复用填充 AA 通道的覆盖合成入口）。端点为 float：整数入口传
 *         整值，QLineF 入口（AA 下）传未取整浮点（亚像素 AA）。 */
static bool painterRaster_drawLineAntialiased(XPainter* self, float fix1,
                                              float fiy1, float fix2,
                                              float fiy2,
                                              int width);
#endif /* XPAINTER_PATH_ON && XPAINTER_RENDERHINT_ON */

/** @brief 画线局部提交的命令参数（设备坐标端点）。 */
typedef struct PainterGpuLineArgs
{
    int m_x1; /**< 端点 1 X（设备坐标）。 */
    int m_y1; /**< 端点 1 Y。 */
    int m_x2; /**< 端点 2 X。 */
    int m_y2; /**< 端点 2 Y。 */
} PainterGpuLineArgs;

/** @brief 画线局部提交回调：重入软件实现（m_gpuActive 已关闭）。
 *  @note  参数与重入目标均为设备坐标端点（painterRaster_drawLineDevice），
 *         不再经过用户→设备映射；用户坐标入口见 painterRaster_drawLine。 */
static void painterGpuDrawLineDeviceCommand(XPainter* self, void* userData)
{
    const PainterGpuLineArgs* args = (const PainterGpuLineArgs*)userData;
    painterRaster_drawLineDevice(self, args->m_x1, args->m_y1,
                                 args->m_x2, args->m_y2, NULL);
}

/**
 * @brief      把一个绘制命令以"软件光栅 + GPU 局部提交"执行。
 * @details    GPU 会话内遇到无快速路径的命令（复杂变换/渐变/斜线/
 *             RasterOp 等）时，不再整帧降级：在一张全帧尺寸的透明局部
 *             画布上以既有软件光栅器执行同一命令（m_image 临时切换、
 *             m_gpuActive 临时关闭——软件路径与纯软件渲染完全同源，
 *             逐像素一致），画布整体经 drawImage 上传 FBO 后恢复状态。
 *             裁剪/合成模式/透明度由软件路径按当前状态自然处理。
 * @param      self 绘制器（须 GPU 会话激活）。
 * @param      drawCommand 命令执行回调（重入对应命令的软件实现；
 *             执行期间 m_gpuActive 为 false，不会再次进入本函数）。
 * @param      userData 命令参数（借用）。
 * @return     true 局部画布已提交；false 会话无效或提交失败。
 */
static bool painterRaster_drawImage(XPainter* self, const XImage* image,
                                    int x, int y);
#if XPAINTER_IMAGE_RECT_ON
struct XPainterImageRectParams;
static bool painterRaster_drawImageRect(XPainter* self,
                                        const struct XPainterImageRectParams* params,
                                        const XImage* image);
#endif /* XPAINTER_IMAGE_RECT_ON */
static bool painterRaster_fillRect(XPainter* self, const XRect* rect,
                                   uint32_t color);

/** @brief drawImage 局部提交参数。 */
typedef struct PainterGpuImageArgs
{
    const XImage* m_image; /**< 源图像（借用，重入期间有效）。 */
    int m_x;               /**< 目标 X（设备坐标）。 */
    int m_y;               /**< 目标 Y。 */
} PainterGpuImageArgs;

/** @brief drawImage 局部提交回调：重入软件实现。 */
static void painterGpuDrawImageCommand(XPainter* self, void* userData)
{
    const PainterGpuImageArgs* args = (const PainterGpuImageArgs*)userData;
    painterRaster_drawImage(self, args->m_image, args->m_x, args->m_y);
}

#if XPAINTER_IMAGE_RECT_ON
/** @brief drawImageRect（目标/源矩形/任意变换）局部提交参数。 */
typedef struct PainterGpuImageRectArgs
{
    const struct XPainterImageRectParams* m_params; /**< 绘制参数（借用，重入期间有效）。 */
    const XImage* m_image;                          /**< 源图像（借用）。 */
} PainterGpuImageRectArgs;

/** @brief drawImageRect 局部提交回调：重入软件实现（支持旋转/切变/透视）。 */
static void painterGpuDrawImageRectCommand(XPainter* self, void* userData)
{
    const PainterGpuImageRectArgs* args =
        (const PainterGpuImageRectArgs*)userData;
    painterRaster_drawImageRect(self, args->m_params, args->m_image);
}
#endif /* XPAINTER_IMAGE_RECT_ON */

/** @brief fillRect 局部提交参数（任意合成模式/变换）。 */
typedef struct PainterGpuFillRectArgs
{
    XRect m_rect;        /**< 目标矩形（设备坐标）。 */
    uint32_t m_color;    /**< 预乘 ARGB32 颜色。 */
} PainterGpuFillRectArgs;

/** @brief fillRect 局部提交回调：重入软件实现（RasterOp 等全模式）。 */
static void painterGpuFillRectCommand(XPainter* self, void* userData)
{
    const PainterGpuFillRectArgs* args =
        (const PainterGpuFillRectArgs*)userData;
    painterRaster_fillRect(self, &args->m_rect, args->m_color);
}

/** @brief drawText 局部提交参数。 */
typedef struct PainterGpuTextArgs
{
    int m_x;              /**< 基线 X。 */
    int m_baselineY;      /**< 基线 Y。 */
    const char* m_utf8;   /**< 文本（借用，重入期间有效）。 */
    uint32_t m_color;     /**< 文本色。 */
} PainterGpuTextArgs;

/** @brief drawText 局部提交回调：重入软件实现（任意变换）。 */
static void painterGpuDrawTextCommand(XPainter* self, void* userData)
{
    const PainterGpuTextArgs* args = (const PainterGpuTextArgs*)userData;
    XPainter_drawText(self, args->m_x, args->m_baselineY,
                      args->m_utf8, args->m_color);
}

static bool painterGpuApplyStateClip(XPainter* self);

/* 软件局部提交的命令类型归因（XGPU_PAINTER_PROF 的 bd* 计数用；
   定义在下方各原语段，此处前置声明以便按指针归类）。 */
static void painterGpuPolyCommand(XPainter* self, void* userData);
static void painterGpuFillContoursCommand(XPainter* self, void* userData);
static void painterGpuPathCommand(XPainter* self, void* userData);

/* ========== 路径裁剪（B4：精确路径光栅裁剪）前置声明 ========== */
/* 对标 Qt raster 引擎的位图裁剪：路径在 setClipPath 时按当时变换
   冻结到设备空间，绘制期经逐像素覆盖掩码与 clipRect/clipRegion 做
   与运算。掩码按 (状态版本号, 目标图像) 惰性重建；未设置路径时
   putPixel 只多一次布尔判定（零开销）。
   守卫与实现章节（XPAINTER_CLIP_ON && XPAINTER_PATH_ON）一致：
   XPainterPath 类型随 XPAINTER_PATH_ON 声明，此前无守卫导致
   PATH_ON=0 组合编译失败（前置声明引用未知类型）。 */
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
static bool painterClipPathActive(const XPainter* self);
static void painterClipMaskCacheReset(XPainter* self);
static bool painterClipMaskEnsure(XPainter* self);
static uint8_t painterClipMaskCoverageAt(XPainter* self, int x, int y);
static bool xpainterPathCopy(XPainterPath* dst, const XPainterPath* src);
static void painterClipPathStateClear(XPainterState* state);
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */

/** @brief 原逐命令局部提交（XGUI_GPU_SYNC=1 调试口径与批量失败回退）。
 *  @details 每命令：全帧临时画布 + readback 快照 + 软件画一笔 + 整帧
 *           drawImage 提交。每命令各带一次管线冲刷，批量化前的原实现。 */
static bool painterGpuSubmitSoftwareCommandLegacy(XPainter* self,
    void (*drawCommand)(XPainter* self, void* userData), void* userData)
{
    XGpuRenderBackend* backend;
    XImage* savedImage;
    bool savedGpu;
    XImage local;
    bool ok;
    if (!self || !self->m_gpuActive || !self->m_gpuBackend || !drawCommand)
        return false;
    backend = self->m_gpuBackend;
    savedImage = self->m_image;
    savedGpu = self->m_gpuActive;
    XImage_init_ex(&local, backend ? XGpuRenderBackend_width(backend) : 0,
                   backend ? XGpuRenderBackend_height(backend) : 0,
                   XImageFormat_ARGB32);
    if (XImage_isNull(&local)) return false;
    self->m_image = &local;
    self->m_gpuActive = false;
    /* 局部画布以"最新画面"为底：先把宿主图像整体上传 FBO（同步帧中
       的 CPU 直写，如 XImage_setPixel），再读回作为快照——需要读取
       既有画面的命令（RasterOp 位运算、非 SourceOver 合成、
       Destination 保留等）才能正确合成，执行后整帧按 Source 覆盖
       提交（未绘制区域等于原内容，等价）。 */
    /* 上传源必须是本 painter 的当前图像（savedImage）：g_xgpuSyncTarget
       是全局注册（可能被其他 painter 污染，实测曾指向 12x2 图像导致
       快照内容错误）。 */
    XGpuRenderBackend_uploadFrame(backend, savedImage);
    /* 同步当前裁剪状态到 GPU scissor：局部提交的 drawImage/drawAlpha
       不经原语快速路径，外部路径残留的 scissor 会裁掉整帧覆盖。
       多矩形/空裁剪（ApplyStateClip 返回 false）时清除 scissor——
       裁剪由局部画布的软件光栅完成，提交 quad 必须全幅。 */
    if (!painterGpuApplyStateClip(self))
        XGpuRenderBackend_setClipRect(backend, NULL);
    if (!XGpuRenderBackend_readback(backend, &local))
    {
        self->m_image = savedImage;
        self->m_gpuActive = savedGpu;
        XClassDeinit(&local);
        return false;
    }
    drawCommand(self, userData);
    self->m_image = savedImage;
    self->m_gpuActive = savedGpu;
    ok = XGpuRenderBackend_drawImage(backend, &local, 0, 0,
                                     XImage_width(&local),
                                     XImage_height(&local), 1.0f, false);
    XClassDeinit(&local);
    return ok;
}

/**
 * @brief      批量版软件局部提交（脏区变体）。
 * @param      cmdRect 命令写入外接矩形（设备/画布坐标，可为 NULL——
 *             此时以裁剪包围盒近似；软件光栅写入恒在裁剪内）。
 * @return     true 命令已上暂存画布（或已按原路径提交）；false 会话
 *             无效且原路径亦失败。
 */
static bool painterGpuSubmitSoftwareCommandRect(XPainter* self,
    void (*drawCommand)(XPainter* self, void* userData), void* userData,
    const XRect* cmdRect)
{
    XGpuRenderBackend* backend;
    XImage* savedImage;
    bool savedGpu;
    uint64_t profRouteT0;
    if (!self || !self->m_gpuActive || !self->m_gpuBackend || !drawCommand)
        return false;
    backend = self->m_gpuBackend;
    profRouteT0 = xpainter_prof_requested() ? xpainter_prof_now_ns() : 0;
    if (!painterGpuSyncRequested())
    {
        /* 目标依赖命令（RasterOp/非 SourceOver 合成）：透明暂存语义
           不成立（等价性依赖 Over 结合律），冲批后走原逐命令路径。 */
        if (self->m_state.m_compositionMode !=
                XPainterCompositionMode_SourceOver)
        {
            painterGpuBatchFlush();
            return painterGpuSubmitSoftwareCommandLegacy(self, drawCommand,
                                                         userData);
        }
        /* 换属主/换会话：先提交上一批（FBO 内容顺序不可乱）。 */
        if (g_gpuBatchActive && g_gpuBatchPainter != self)
            painterGpuBatchFlush();
        if (!g_gpuBatchActive)
        {
            /* 暂存画布尺寸不随会话重建漂移：不符即重建。 */
            if (g_gpuBatchCanvasInited &&
                (XImage_width(&g_gpuBatchCanvas) !=
                     XGpuRenderBackend_width(backend) ||
                 XImage_height(&g_gpuBatchCanvas) !=
                     XGpuRenderBackend_height(backend)))
            {
                XClassDeinit(&g_gpuBatchCanvas);
                g_gpuBatchCanvasInited = false;
                g_gpuBatchClearBits = NULL; /* 画布已释放，行清缓存同步失效。 */
                g_gpuBatchClearBpl = 0;
            }
            if (!g_gpuBatchCanvasInited)
            {
                XImage_init_ex(&g_gpuBatchCanvas,
                               XGpuRenderBackend_width(backend),
                               XGpuRenderBackend_height(backend),
                               XImageFormat_ARGB32);
                g_gpuBatchCanvasInited =
                    !XImage_isNull(&g_gpuBatchCanvas);
                if (g_gpuBatchCanvasInited)
                {
                    /* 透明底（预乘 ARGB32 全零=全透明）。 */
                    XImage_fillRect(&g_gpuBatchCanvas, NULL, 0u);
                    g_gpuBatchCanvasTransparent = true;
                    /* 尺寸镜像随建随更（route 逐命令钳位读这里）。 */
                    g_gpuBatchCanvasW = XImage_width(&g_gpuBatchCanvas);
                    g_gpuBatchCanvasH = XImage_height(&g_gpuBatchCanvas);
                    /* 行清缓存随建随更：画布仅此一处 init，deinit 一处
                       同步失效，无悬空窗口。 */
                    g_gpuBatchClearBits = XImage_bits(&g_gpuBatchCanvas);
                    g_gpuBatchClearBpl =
                        XImage_bytesPerLine(&g_gpuBatchCanvas);
                }
            }
            if (g_gpuBatchCanvasInited)
            {
                g_gpuBatchActive = true;
                g_gpuBatchPainter = self;
                g_gpuBatchBackend = backend;
                g_gpuBatchHasDirty = false;
                /* Commands may write the canvas from here on: the ledger
                   only re-arms at the flush/clear points above. */
                g_gpuBatchCanvasTransparent = false;
                g_gpuBatchDirty.x = 0;
                g_gpuBatchDirty.y = 0;
                g_gpuBatchDirty.width = 0;
                g_gpuBatchDirty.height = 0;
            }
        }
        if (g_gpuBatchActive)
        {
            /* 脏区累计：命令几何 ∩ 裁剪包围盒（无命令几何时取裁剪包围
               盒——软件光栅写入恒在裁剪内，裁剪外的画布像素保持透明）。 */
            XRect bound;
            bool hasBound = false;
#if XPAINTER_CLIP_ON
            if (self->m_state.m_hasClip && self->m_state.m_hasClipRect)
            {
                bound = self->m_state.m_clipRect;
                hasBound = true;
            }
#if XPAINTER_CLIP_REGION_ON
            if (!hasBound && self->m_state.m_hasClip &&
                self->m_state.m_clipRegion.count > 0)
            {
                XRegion_boundingRect(&self->m_state.m_clipRegion, &bound);
                hasBound = true;
            }
#endif /* XPAINTER_CLIP_REGION_ON */
#endif /* XPAINTER_CLIP_ON */
            if (cmdRect)
            {
                if (!hasBound)
                {
                    bound = *cmdRect;
                    hasBound = true;
                }
                else
                {
                    bound = XRect_intersected(&bound, cmdRect);
                }
            }
            else if (!hasBound)
            {
                /* 既无命令几何也无裁剪：软件光栅写入上界=整幅画布。
                   不得留空——脏区不累计会使冲批整幅提交被跳过，本批
                   内容静默丢失（2026-09-24 渐变回退链丢内容根因）。 */
                bound.x = 0;
                bound.y = 0;
                bound.width = xgpu_batch_canvas_width(backend);
                bound.height = xgpu_batch_canvas_height(backend);
                hasBound = bound.width > 0 && bound.height > 0;
            }
            if (hasBound && bound.width > 0 && bound.height > 0)
            {
                int cw = xgpu_batch_canvas_width(backend);
                int ch = xgpu_batch_canvas_height(backend);
                if (bound.x < 0) { bound.width += bound.x; bound.x = 0; }
                if (bound.y < 0) { bound.height += bound.y; bound.y = 0; }
                if (bound.x + bound.width > cw) bound.width = cw - bound.x;
                if (bound.y + bound.height > ch) bound.height = ch - bound.y;
                if (bound.width > 0 && bound.height > 0)
                {
                    if (!g_gpuBatchHasDirty)
                    {
                        g_gpuBatchDirty = bound;
                        g_gpuBatchHasDirty = true;
                    }
                    else
                    {
                        int x0 = g_gpuBatchDirty.x < bound.x
                                     ? g_gpuBatchDirty.x : bound.x;
                        int y0 = g_gpuBatchDirty.y < bound.y
                                     ? g_gpuBatchDirty.y : bound.y;
                        int x1 = g_gpuBatchDirty.x + g_gpuBatchDirty.width;
                        int y1 = g_gpuBatchDirty.y + g_gpuBatchDirty.height;
                        if (bound.x + bound.width > x1)
                            x1 = bound.x + bound.width;
                        if (bound.y + bound.height > y1)
                            y1 = bound.y + bound.height;
                        g_gpuBatchDirty.x = x0;
                        g_gpuBatchDirty.y = y0;
                        g_gpuBatchDirty.width = x1 - x0;
                        g_gpuBatchDirty.height = y1 - y0;
                    }
                }
            }
            savedImage = self->m_image;
            savedGpu = self->m_gpuActive;
            self->m_image = &g_gpuBatchCanvas;
            self->m_gpuActive = false;
            if (xpainter_prof_requested())
            {
                g_xpainterProf.m_routeNs +=
                    xpainter_prof_now_ns() - profRouteT0;
                ++g_xpainterProf.m_routeCount;
            }
            profRouteT0 = xpainter_prof_requested()
                              ? xpainter_prof_now_ns() : 0;
            drawCommand(self, userData);
            if (xpainter_prof_requested())
            {
                g_xpainterProf.m_batchDrawNs +=
                    xpainter_prof_now_ns() - profRouteT0;
                ++g_xpainterProf.m_batchDrawCount;
                if (drawCommand == painterGpuFillRectCommand)
                    ++g_xpainterProf.m_bdFillRect;
                else if (drawCommand == painterGpuPolyCommand)
                    ++g_xpainterProf.m_bdPoly;
                else if (drawCommand == painterGpuPathCommand)
                    ++g_xpainterProf.m_bdPath;
                else if (drawCommand == painterGpuFillContoursCommand)
                    ++g_xpainterProf.m_bdFillContours;
                else if (drawCommand == painterGpuDrawTextCommand)
                    ++g_xpainterProf.m_bdText;
                else if (drawCommand == painterGpuDrawImageCommand ||
                         drawCommand == painterGpuDrawImageRectCommand)
                    ++g_xpainterProf.m_bdImage;
                else if (drawCommand == painterGpuDrawLineDeviceCommand)
                    ++g_xpainterProf.m_bdLine;
                else
                    ++g_xpainterProf.m_bdOther;
            }
            self->m_image = savedImage;
            self->m_gpuActive = savedGpu;
            /* 提交延迟至失效点：本函数不再每命令做快照/上传。 */
            return true;
        }
        /* setup 失败（画布分配）：退回原逐命令路径。 */
    }
    return painterGpuSubmitSoftwareCommandLegacy(self, drawCommand,
                                                 userData);
}

/**
 * @brief      把一个绘制命令以"软件光栅 + GPU 局部提交"执行（批量版）。
 * @details    GPU 会话内遇到无快速路径的命令（复杂变换/渐变/斜线/
 *             RasterOp 等）时不再整帧降级。批量快路径：同属主连续命
 *             令共享持久全帧透明暂存画布——批内命令软件画上画布（
 *             m_image 临时切换、m_gpuActive 临时关闭，与纯软件渲染
 *             逐像素同源），提交延迟到失效点（painterGpuBatchFlush：
 *             下一条原语直呼/帧末/整帧降级）一次脏区 SourceOver 混合
 *             提交。XGUI_GPU_SYNC=1 时退回原逐命令路径（每命令立即
 *             可见的调试契约）；批量 setup 失败同样退回，行为不劣化。
 * @param      self 绘制器（须 GPU 会话激活）。
 * @param      drawCommand 命令执行回调（重入对应命令的软件实现；
 *             执行期间 m_gpuActive 为 false，不会再次进入本函数）。
 * @param      userData 命令参数（借用）。
 * @return     true 命令已上暂存画布（或已按原路径提交）；false 会话
 *             无效且原路径亦失败。
 */
static bool painterGpuSubmitSoftwareCommand(XPainter* self,
    void (*drawCommand)(XPainter* self, void* userData), void* userData)
{
    return painterGpuSubmitSoftwareCommandRect(self, drawCommand, userData,
                                               NULL);
}

static bool painterEffectiveTransform(const XPainterState* state,
                                      XImageTransform* transform);
static uint32_t painterGradientColorAt(const XPainterGradient* g, float t);
static bool painterMatrixIsIdentity(const XImageTransform* matrix);
static bool painterMatrixTranslation(const XImageTransform* matrix,
                                     float* outX, float* outY);
/* [2026-11-23 性能] 「单位或纯平移」单次扫描判定：多个热路径原先写
   painterMatrixIsIdentity() || painterMatrixTranslation()，两次各扫 9 个
   矩阵字段；本函数一次扫完并输出平移量（恒等即 dx=dy=0），判定集合与
   两者之并完全相同（同一 1.0e-6 容差）。 */
static bool painterMatrixAxisShift(const XImageTransform* matrix,
                                   float* outX, float* outY);
/** @brief 线性渐变矩形填充的 GPU 快速路径（方向 B 首步）。
 *  @details 轴对齐（垂直/水平）线性渐变生成 256 级 LUT 小纹理，经
 *           drawImageUv 子矩形采样一次性提交——替代整条命令的软件
 *           局部提交（省一次全帧读回+全帧上传）。支持纯平移/恒等变
 *           换、Source/SourceOver、单矩形裁剪；XGUI_GPU_SYNC=1 与
 *           其他形态返回 false 走既有软件路径（调试像素契约不变）。
 *           LUT 采样 t 值逐点钳位实现 Qt pad 延展语义。 */
static bool painterGpuFillRectGradient(XPainter* self, const XRect* rect,
                                       const XPainterGradient* gradient)
{
    XImageTransform transform;
    float tx = 0.0f;
    float ty = 0.0f;
    float gx0;
    float gy0;
    float gx1;
    float gy1;
    float tA;
    float tB;
    XImage lut;
    int lutW;
    int lutH;
    int i;
    bool ok;
    if (!self || !self->m_gpuActive || !self->m_gpuBackend || !rect ||
        !gradient)
        return false;
    if (gradient->m_stopCount <= 0) return false;
    if (self->m_state.m_compositionMode != XPainterCompositionMode_Source &&
        self->m_state.m_compositionMode != XPainterCompositionMode_SourceOver)
        return false;
    if (painterGpuSyncRequested()) return false; /* 门控口径与批量层统一：SYNC 开走 legacy。 */
    gx0 = gradient->m_startX;
    gy0 = gradient->m_startY;
    gx1 = gradient->m_endX;
    gy1 = gradient->m_endY;
    /* 轴对齐判定（垂直：x 恒定，t 沿 y；水平：y 恒定，t 沿 x）。 */
    if (fabsf(gx0 - gx1) < 0.001f && fabsf(gy0 - gy1) >= 0.001f)
    {
        lutW = 1;
        lutH = 256;
    }
    else if (fabsf(gy0 - gy1) < 0.001f && fabsf(gx0 - gx1) >= 0.001f)
    {
        lutW = 256;
        lutH = 1;
    }
    else
    {
        return false; /* 斜向渐变：回退软件。 */
    }
    /* 变换：恒等或纯平移（设备坐标 = 用户坐标 + 平移）。 */
    {
        /* painterEffectiveTransform 定义在本函数之后：经前置声明使用。 */
        if (!painterEffectiveTransform(&self->m_state, &transform))
            return false;
        if (!painterMatrixAxisShift(&transform, &tx, &ty))
            return false;
    }
    /* 矩形两端在渐变轴上的参数（pad 延展在采样时钳位）。 */
    if (lutH > 1)
    {
        float span = gy1 - gy0;
        tA = ((float)rect->y + ty - gy0) / span;
        tB = ((float)rect->y + ty + rect->height - gy0) / span;
    }
    else
    {
        float span = gx1 - gx0;
        tA = ((float)rect->x + tx - gx0) / span;
        tB = ((float)rect->x + tx + rect->width - gx0) / span;
    }
    if (!isfinite(tA) || !isfinite(tB)) return false;
    XImage_init_ex(&lut, lutW, lutH, XImageFormat_ARGB32);
    if (XImage_isNull(&lut)) return false;
    for (i = 0; i < 256; ++i)
    {
        float t = tA + ((float)i + 0.5f) / 256.0f * (tB - tA);
        uint32_t color = painterGradientColorAt(gradient, t);
        if (lutW > 1)
            XImage_setPixel(&lut, i, 0, color);
        else
            XImage_setPixel(&lut, 0, i, color);
    }
    painterGpuBatchFlush(); /* 批量：待定批先回 FBO。 */
#if XPAINTER_CLIP_ON
    if (self->m_state.m_hasClip)
        XGpuRenderBackend_setClipRect(self->m_gpuBackend,
                                      &self->m_state.m_clipRect);
    else
        XGpuRenderBackend_setClipRect(self->m_gpuBackend, NULL);
#endif /* XPAINTER_CLIP_ON */
    ok = XGpuRenderBackend_drawImageUv(
        self->m_gpuBackend, &lut, rect->x + (int)tx, rect->y + (int)ty,
        rect->width, rect->height, 0.0f, 0.0f, 1.0f, 1.0f,
        self->m_state.m_opacity,
        self->m_state.m_compositionMode ==
            XPainterCompositionMode_SourceOver);
    XClassDeinit(&lut);
    return ok;
}




#if XPAINTER_CLIP_ON
/**
 * @brief      把绘制器状态裁剪同步到 GPU scissor。
 * @details    单矩形裁剪（或单矩形 region）映射为 scissor；多矩形 region
 *             与空裁剪矩形超出 GPU 快速路径能力，返回 false 由调用方整帧
 *             降级软件。无裁剪时清除 scissor。
 * @return     true 已同步；false 裁剪状态不受支持（调用方应降级）。
 */
static bool painterGpuApplyStateClip(XPainter* self)
{
    bool hasClip;
    XRect clipDevice;
    uint64_t profT0;
    if (!self || !self->m_gpuBackend) return false;
    profT0 = xpainter_prof_requested() ? xpainter_prof_now_ns() : 0;
    hasClip = self->m_state.m_hasClip;
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
    /* 精确路径裁剪：scissor 只能表达矩形，路径掩码由软件光栅完成，
       返回 false 让调用方整帧走既有软件局部提交模式。 */
    if (self->m_state.m_hasClipPath)
        return false;
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
#if XPAINTER_CLIP_REGION_ON
    if (hasClip && !XRegion_isEmpty(&self->m_state.m_clipRegion) &&
        self->m_state.m_clipRegion.count > 1)
        return false; /* 多矩形区域裁剪：GPU 原语暂不支持 → 软件。 */
#endif /* XPAINTER_CLIP_REGION_ON */
    if (hasClip && (self->m_state.m_clipRect.width <= 0 ||
                    self->m_state.m_clipRect.height <= 0))
        return false;
    clipDevice = self->m_state.m_clipRect;
#if XPAINTER_CLIP_REGION_ON
    if (hasClip && self->m_state.m_clipRegion.count == 1)
        clipDevice = self->m_state.m_clipRegion.rects[0];
#endif /* XPAINTER_CLIP_REGION_ON */
    /* 表面裁剪（帧脏区包围盒）也须在 GPU 侧生效（2026-11-01 订正）：
       SW 侧由 putPixel/fillRect/blend 逐点限幅（XPainter.c:3226/3392/
       3502/3652 查 g_surfaceClipRect），GPU 侧此前**只取 painter 状态
       裁剪** ⇒ 脏区外的笔画在 GPU 路径会多画（板端实测：SW 缺墨而
       GPU 有墨的整段底横，65 px 结构性差异）。
       无状态裁剪时以整幅为目标（再与表面裁剪求交）；表面裁剪经
       g_surfaceClipImage 身份核对（与 SW 侧同一护栏，避免嵌套窗口
       绘制时误用他窗的裁剪框）。 */
    {
        bool surfaceClipped = 0;
        if (g_surfaceClipActive && self->m_image &&
            self->m_image == g_surfaceClipImage)
        {
            XRect surface = g_surfaceClipRect;
            if (!hasClip)
            {
                clipDevice.x = 0;
                clipDevice.y = 0;
                clipDevice.width = XImage_width(self->m_image);
                clipDevice.height = XImage_height(self->m_image);
            }
            /* [2026-11-23 性能] 状态裁剪已落在表面裁剪内 ⇒ 交集即自身：
               跳过 XRect_intersected 的 64 位边规范化运算。窗口帧里
               begin_image 会把表面裁剪继承成状态裁剪（同一矩形），本快路
               命中率极高；不命中才走通用实现（语义逐值不变：两矩形宽高
               均 ≥ 0 时 XRect_intersected 与集合交等价，越界用 int64 比较）。
               交替 A/B（同机同时段 6 轮）实测主线程 CPU 0.747→0.7185
               ms/帧（−3.8%，6/6 全胜）。 */
            if (clipDevice.width >= 0 && clipDevice.height >= 0 &&
                surface.width >= 0 && surface.height >= 0 &&
                (int64_t)clipDevice.x >= (int64_t)surface.x &&
                (int64_t)clipDevice.y >= (int64_t)surface.y &&
                (int64_t)clipDevice.x + (int64_t)clipDevice.width <=
                    (int64_t)surface.x + (int64_t)surface.width &&
                (int64_t)clipDevice.y + (int64_t)clipDevice.height <=
                    (int64_t)surface.y + (int64_t)surface.height)
            {
                /* 已包含：保持 clipDevice 不变。 */
            }
            else
            {
                clipDevice = XRect_intersected(&clipDevice, &surface);
            }
            surfaceClipped = 1;
        }
        if (surfaceClipped && (clipDevice.width <= 0 ||
                               clipDevice.height <= 0))
        {
            /* 表面裁剪与目标无交集 ⇒ 本次绘制无可见输出：置空矩形
               （scissor 宽高为 0 ⇒ 硬件丢弃全部片元），与 SW 侧
               「逐点限幅后无像素写入」等价。 */
            clipDevice.width = 0;
            clipDevice.height = 0;
        }
        XGpuRenderBackend_setClipRect(self->m_gpuBackend,
                                      (hasClip || surfaceClipped)
                                          ? &clipDevice : NULL);
    }
    if (xpainter_prof_requested())
    {
        /* 计成功路径（含驱动 setClipRect 调用）；上方不支持形态的
           早退分支无驱动调用，成本≈环境判定，不单独计时。 */
        g_xpainterProf.m_clipNs += xpainter_prof_now_ns() - profT0;
        ++g_xpainterProf.m_clipCount;
    }
    return true;
}
#else /* !XPAINTER_CLIP_ON */
/** @brief 无裁剪能力构建：GPU 原语始终清除 scissor。 */
static bool painterGpuApplyStateClip(XPainter* self)
{
    uint64_t profT0;
    if (!self || !self->m_gpuBackend) return false;
    profT0 = xpainter_prof_requested() ? xpainter_prof_now_ns() : 0;
    XGpuRenderBackend_setClipRect(self->m_gpuBackend, NULL);
    if (xpainter_prof_requested())
    {
        g_xpainterProf.m_clipNs += xpainter_prof_now_ns() - profT0;
        ++g_xpainterProf.m_clipCount;
    }
    return true;
}
#endif /* XPAINTER_CLIP_ON */

#else /* !(XPLATFORMINTEGRATION_ON && XGPU_ON) */
/* 对标 GPU 关闭构建：回读入口退化为空操作（与上方 GPU 分支内
   XPLATFORMINTEGRATION_ON && XGPU_ON 不成立时的同函数体一致），
   调用点（XPainter_end 等）无需逐处加守卫。 */
static void xgpu_sync_readback_if_requested(XPainter* self)
{
    (void)self;
}
/* 对标：设备坐标画线入口的原型原先只在 GPU 分支内声明，全裁剪
   配置下 painterRaster_drawLine 调用它需要先行声明。 */
static bool painterRaster_drawLineDevice(XPainter* self, int ix1, int iy1,
                                         int ix2, int iy2,
                                         const XImageTransform* known);
#define XPAINTER_GPU_FALLBACK(self) ((void)(self))
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */

/**
 * @brief      恢复 XPainterState 的默认值。
 * @param state 待初始化的状态指针。
 */
/* 表面裁剪（surface clip）文件级状态：**定义已迁至 GPU 守卫区之前**
   （2026-11-01，迁位理由见该处块注：GPU 的 scissor 同步亦消费此状态）。
   此处仅留指针注释，勿重复定义（C2374）。 */

void XPainter_setSurfaceClipRect(const XRect* rect, XImage* target)
{
    if (rect && target && rect->width > 0 && rect->height > 0)
    {
        g_surfaceClipRect = *rect;
        g_surfaceClipImage = target;
        g_surfaceClipActive = 1;
    }
    else
    {
        g_surfaceClipActive = 0;
    }
}

void XPainter_clearSurfaceClipRect(void)
{
    g_surfaceClipActive = 0;
}

int XPainter_surfaceClipActive(void)
{
    return g_surfaceClipActive && g_surfaceClipRect.width > 0 &&
           g_surfaceClipRect.height > 0;
}

const XRect* XPainter_surfaceClipRect(void)
{
    return g_surfaceClipActive ? &g_surfaceClipRect : NULL;
}

XImage* XPainter_surfaceClipTarget(void)
{
    return g_surfaceClipActive ? g_surfaceClipImage : NULL;
}

static void painterDefaultState(XPainterState* state)
{
    XMemset(state, 0, sizeof(*state));
#if XPAINTER_PENSTYLE_ON
    state->m_penStyle = XPainterPenStyle_SolidLine;
    state->m_penCap = XPainterPenCapStyle_SquareCap;
    state->m_penJoin = XPainterPenJoinStyle_BevelJoin;
    state->m_miterLimit = 2.0f; /* 对标 QPen 默认 miterLimit。 */
#endif
    state->m_penColor = 0xff000000u;   /* 默认黑色不透明画笔 */
    state->m_penWidth = 1;
    state->m_brushColor = 0xff000000u; /* 画刷颜色；默认样式为 NoBrush */
#if XPAINTER_BRUSH_ON
    /* QPainter/QBrush 默认构造结果是 NoBrush；颜色仍保留黑色，供
       setBrushStyle(SolidPattern) 后直接使用。 */
    state->m_brush.m_style = XPainterBrushStyle_NoBrush;
    state->m_brush.m_color = 0xff000000u;
#endif
#if XPAINTER_BRUSH_ORIGIN_ON
    state->m_brushOriginX = 0.0f;
    state->m_brushOriginY = 0.0f;
#endif
    state->m_backgroundColor = 0xffffffffu; /* 默认背景不透明白 */
#if XPAINTER_BACKGROUND_ON
    state->m_backgroundMode = XPainterBackgroundMode_Transparent;
#if XPAINTER_BRUSH_ON
    /* QPainter::QPainterState::init() 默认背景画刷为不透明白色实心。 */
    state->m_backgroundBrush.m_style = XPainterBrushStyle_SolidPattern;
    state->m_backgroundBrush.m_color = 0xffffffffu;
#endif /* XPAINTER_BRUSH_ON */
#endif /* XPAINTER_BACKGROUND_ON */
#if XPAINTER_CLIP_ON
    state->m_hasClip = false;
    state->m_hasClipRect = false;
    state->m_clipRect = (XRect){ 0, 0, 0, 0 };
    state->m_clipOperation = XPainterClipOperation_NoClip;
#if XPAINTER_CLIP_REGION_ON
    XRegion_init(&state->m_clipRegion);
#endif /* XPAINTER_CLIP_REGION_ON */
#endif /* XPAINTER_CLIP_ON */
    state->m_transform.m11 = 1.0f;     /* 默认单位矩阵 */
    state->m_transform.m22 = 1.0f;
    state->m_transform.m33 = 1.0f;
    state->m_devicePixelRatio = 1.0f;  /* 无 DPR 层（begin_image 从图像元数据载入） */
#if XPAINTER_WORLD_MATRIX_ON
    state->m_worldMatrixEnabled = false;
#endif /* XPAINTER_WORLD_MATRIX_ON */
#if XPAINTER_VIEW_TRANSFORM_ON
    state->m_viewTransformEnabled = false;
#endif /* XPAINTER_VIEW_TRANSFORM_ON */
    state->m_opacity = 1.0f;
    state->m_compositionMode = XPainterCompositionMode_SourceOver;
#if XPAINTER_RENDERHINT_ON
    state->m_renderHints = XPainterRenderHint_TextAntialiasing;
#endif /* XPAINTER_RENDERHINT_ON */
#if XPAINTER_LAYOUT_DIRECTION_ON
    /* QPainterState::init() takes the application's effective direction.  In
       Qt 6.8 the static default is LeftToRight even before a GUI application
       is constructed; map the project application state when available. */
#if XGUIAPPLICATION_ON
    state->m_layoutDirection =
        XGuiApplication_layoutDirection() == XGuiLayoutDirection_RightToLeft
            ? XPainterLayoutDirection_RightToLeft
            : XPainterLayoutDirection_LeftToRight;
#else
    state->m_layoutDirection = XPainterLayoutDirection_LeftToRight;
#endif /* XGUIAPPLICATION_ON */
#endif /* XPAINTER_LAYOUT_DIRECTION_ON */
    XFont_init(&state->m_font);
}

/**
 * @brief      判断变换矩阵是否为单位矩阵。
 * @param matrix 变换矩阵指针（非 NULL）。
 * @return 是单位矩阵返回 true。
 */
static bool painterMatrixIsIdentity(const XImageTransform* matrix)
{
    return matrix &&
           fabsf(matrix->m11 - 1.0f) < 1.0e-6f &&
           fabsf(matrix->m12) < 1.0e-6f &&
           fabsf(matrix->m21) < 1.0e-6f &&
           fabsf(matrix->m22 - 1.0f) < 1.0e-6f &&
           fabsf(matrix->dx) < 1.0e-6f &&
           fabsf(matrix->dy) < 1.0e-6f &&
           fabsf(matrix->m13) < 1.0e-6f &&
           fabsf(matrix->m23) < 1.0e-6f &&
           fabsf(matrix->m33 - 1.0f) < 1.0e-6f;
}

/** @brief 单位变换；用于关闭世界或视图变换时的矩阵构造。 */
static const XImageTransform g_painterIdentityTransform = {
    1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f
};

/** @brief 判断变换矩阵是否为纯平移（单位旋转/缩放 + dx/dy 偏移）。
 * @return 是纯平移返回 true 并输出偏移；否则 false。 */
static bool painterMatrixTranslation(const XImageTransform* matrix,
                                     float* outDx, float* outDy)
{
    if (!matrix ||
        fabsf(matrix->m11 - 1.0f) >= 1.0e-6f ||
        fabsf(matrix->m12) >= 1.0e-6f ||
        fabsf(matrix->m21) >= 1.0e-6f ||
        fabsf(matrix->m22 - 1.0f) >= 1.0e-6f ||
        fabsf(matrix->m13) >= 1.0e-6f ||
        fabsf(matrix->m23) >= 1.0e-6f ||
        fabsf(matrix->m33 - 1.0f) >= 1.0e-6f)
        return false;
    if (outDx) *outDx = matrix->dx;
    if (outDy) *outDy = matrix->dy;
    return true;
}

/** @brief 判断变换矩阵是否为单位或纯平移（一次扫描，输出平移量）。
 * @details 与原「painterMatrixIsIdentity || painterMatrixTranslation」的
 *          判定集合逐值等价：轴对齐单位分量 + 无透视 + m33=1；恒等时
 *          dx/dy 为 0。热路径（画线/填充/贴图，每帧数千次）省一遍
 *          9 字段扫描（2026-11-23 采样：两个辅助函数合计 ~2% exe CPU）。 */
static bool painterMatrixAxisShift(const XImageTransform* matrix,
                                   float* outX, float* outY)
{
    if (!matrix ||
        fabsf(matrix->m11 - 1.0f) >= 1.0e-6f ||
        fabsf(matrix->m12) >= 1.0e-6f ||
        fabsf(matrix->m21) >= 1.0e-6f ||
        fabsf(matrix->m22 - 1.0f) >= 1.0e-6f ||
        fabsf(matrix->m13) >= 1.0e-6f ||
        fabsf(matrix->m23) >= 1.0e-6f ||
        fabsf(matrix->m33 - 1.0f) >= 1.0e-6f)
        return false;
    if (outX) *outX = matrix->dx;
    if (outY) *outY = matrix->dy;
    return true;
}

/** @brief 判断变换矩阵是否为纯轴对齐等比缩放（可含任意平移）。
 * @details DPR 渲染链（Qt qpainter.cpp:626-643 updateMatrix：hidpi
 *          尺度变换乘在 world/view 之后）在 widget 绘制器上的有效变换
 *          就是「等比 scale(dpr) + 平移」，供字形/矩形快速路径放行。
 *          旋转/剪切/非等比/透视一律 false——调用方回退既有变换感知
 *          慢路径（fillPath / 逐像素逆映射）。容差与
 *          painterMatrixTranslation 同为 1.0e-6（矩阵由 painterScale
 *          精确构造，非浮点累积）。 */
static bool painterMatrixUniformScale(const XImageTransform* matrix,
                                      float* outScale)
{
    float s;
    if (!matrix ||
        fabsf(matrix->m12) >= 1.0e-6f ||
        fabsf(matrix->m21) >= 1.0e-6f ||
        fabsf(matrix->m13) >= 1.0e-6f ||
        fabsf(matrix->m23) >= 1.0e-6f ||
        fabsf(matrix->m33 - 1.0f) >= 1.0e-6f ||
        fabsf(matrix->m11 - matrix->m22) >= 1.0e-6f ||
        !(matrix->m11 > 0.0f) ||
        !isfinite(matrix->m11) ||
        !isfinite(matrix->dx) || !isfinite(matrix->dy))
        return false;
    s = matrix->m11;
    if (outScale) *outScale = s;
    return true;
}

/** @brief 判断变换矩阵是否为纯轴对齐缩放（可含任意平移，允许 X/Y
 *          非等比）。
 * @details 供矩形类快速路径（fillRect）使用：轴对齐矩形经此变换仍为
 *          轴对齐矩形，两角正映射 + floor/ceil 即得设备包围盒，无需
 *          逐像素逆映射。字形路径用 painterMatrixUniformScale（等比
 *          强约束，非等比字形无既有口径）。 */
static bool painterMatrixAxisAlignedScale(const XImageTransform* matrix)
{
    return matrix &&
           fabsf(matrix->m12) < 1.0e-6f &&
           fabsf(matrix->m21) < 1.0e-6f &&
           fabsf(matrix->m13) < 1.0e-6f &&
           fabsf(matrix->m23) < 1.0e-6f &&
           fabsf(matrix->m33 - 1.0f) < 1.0e-6f &&
           matrix->m11 > 0.0f && matrix->m22 > 0.0f &&
           isfinite(matrix->m11) && isfinite(matrix->m22) &&
           isfinite(matrix->dx) && isfinite(matrix->dy);
}

/**
 * @brief      用齐次变换矩阵映射一个点。
 * @param matrix 变换矩阵指针。
 * @param x 源 X 坐标。
 * @param y 源 Y 坐标。
 * @param outX 输出 X 坐标。
 * @param outY 输出 Y 坐标。
 * @return 映射成功返回 true；透视分母过小或结果非有限值返回 false。
 */
static bool painterMapPoint(const XImageTransform* matrix, float x, float y,
                            float* outX, float* outY)
{
    float denominator;
    float px;
    float py;
    if (!matrix || !outX || !outY) return false;
    /* [2026-11-23 性能] 仿射无透视（m13=m23=0, m33=1）是绝对主流形态
       （恒等/平移/缩放/旋转/错切全部命中）：跳过除法与分母检查。
       采样中 painterMapPoint 占 ~2.7%（线端点每帧数千次映射，每次
       两次除法）。像素口径不变：除法结果与乘法结果在 m33=1、
       分母恒 1 时逐位相同。 */
    if (matrix->m13 == 0.0f && matrix->m23 == 0.0f &&
        matrix->m33 == 1.0f)
    {
        if (matrix->m12 == 0.0f && matrix->m21 == 0.0f)
        {
            px = matrix->m11 * x + matrix->dx;
            py = matrix->m22 * y + matrix->dy;
        }
        else
        {
            px = matrix->m11 * x + matrix->m21 * y + matrix->dx;
            py = matrix->m12 * x + matrix->m22 * y + matrix->dy;
        }
        if (!isfinite(px) || !isfinite(py)) return false;
        *outX = px;
        *outY = py;
        return true;
    }
    denominator = matrix->m13 * x + matrix->m23 * y + matrix->m33;
    if (fabsf(denominator) < 1.0e-8f) return false;
    px = (matrix->m11 * x + matrix->m21 * y + matrix->dx) / denominator;
    py = (matrix->m12 * x + matrix->m22 * y + matrix->dy) / denominator;
    if (!isfinite(px) || !isfinite(py)) return false;
    *outX = px;
    *outY = py;
    return true;
}

/**
 * @brief      3x3 齐次矩阵求逆。
 * @param m 源矩阵指针。
 * @param out 输出逆矩阵指针。
 * @return 可逆（行列式非零）返回 true。
 * @note       矩阵按 XImageTransform 布局存储：
 *             [ m11 m21 dx ]
 *             [ m12 m22 dy ]
 *             [ m13 m23 m33 ]
 */
static bool painterMatrixInvert(const XImageTransform* m, XImageTransform* out)
{
    float a, b, c, d, e, f, g, h, i;
    float det;
    float inv;
    if (!m || !out) return false;
    a = m->m11; b = m->m21; c = m->dx;
    d = m->m12; e = m->m22; f = m->dy;
    g = m->m13; h = m->m23; i = m->m33;
    det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (fabsf(det) < 1.0e-8f) return false;
    inv = 1.0f / det;
    out->m11 = (e * i - f * h) * inv;
    out->m12 = (f * g - d * i) * inv;
    out->m21 = (c * h - b * i) * inv;
    out->m22 = (a * i - c * g) * inv;
    out->dx  = (b * f - c * e) * inv;
    out->dy  = (c * d - a * f) * inv;
    out->m13 = (d * h - e * g) * inv;
    out->m23 = (b * g - a * h) * inv;
    out->m33 = (a * e - b * d) * inv;
    return true;
}

/**
 * @brief      矩阵级联（result = a * b，先应用 a、再应用 b）。
 * @param a 先作用于逻辑坐标的矩阵。
 * @param b 后作用于坐标的矩阵。
 * @return 级联结果；矩阵存储和映射顺序与 Qt QTransform 一致。
 */
static XImageTransform painterMatrixMultiply(const XImageTransform* a,
                                             const XImageTransform* b)
{
    XImageTransform r;
    /*
     * XImageTransform uses Qt's row-vector field layout:
     * [m11 m12 m13] [m21 m22 m23] [dx dy m33].
     * Keep this explicit instead of converting through a temporary matrix;
     * it is used by all embedded transform paths and must preserve the
     * exact QTransform::operator* ordering.
     */
    r.m11 = a->m11 * b->m11 + a->m12 * b->m21 + a->m13 * b->dx;
    r.m12 = a->m11 * b->m12 + a->m12 * b->m22 + a->m13 * b->dy;
    r.m13 = a->m11 * b->m13 + a->m12 * b->m23 + a->m13 * b->m33;
    r.m21 = a->m21 * b->m11 + a->m22 * b->m21 + a->m23 * b->dx;
    r.m22 = a->m21 * b->m12 + a->m22 * b->m22 + a->m23 * b->dy;
    r.m23 = a->m21 * b->m13 + a->m22 * b->m23 + a->m23 * b->m33;
    r.dx  = a->dx  * b->m11 + a->dy  * b->m21 + a->m33 * b->dx;
    r.dy  = a->dx  * b->m12 + a->dy  * b->m22 + a->m33 * b->dy;
    r.m33 = a->dx  * b->m13 + a->dy  * b->m23 + a->m33 * b->m33;
    return r;
}

#if XPAINTER_VIEW_TRANSFORM_ON
/* 应用级 window/viewport 视图状态：统一坐标变换（渲染正变换 vs 输入逆
 * 变换）的单一比例存储。宽度或高度非正即视为未激活，映射恒等；激活
 * 条件与 painterViewFactors 的退化判定一致。 */
static XRect g_xpainterViewWindow = { 0, 0, 0, 0 };   /* 逻辑窗口矩形。 */
static XRect g_xpainterViewViewport = { 0, 0, 0, 0 }; /* 设备视口矩形。 */

/**
 * @brief      判断应用级视图状态是否处于激活（可映射）状态。
 * @return 窗口与视口的宽高均为正返回 true。
 */
static bool painterClassViewTransformActive(void)
{
    return g_xpainterViewWindow.width > 0 && g_xpainterViewWindow.height > 0 &&
           g_xpainterViewViewport.width > 0 &&
           g_xpainterViewViewport.height > 0;
}

/**
 * @brief      由 window/viewport 矩形计算 X/Y 独立缩放比例（同源公式）。
 * @details    统一坐标变换的唯一比例计算点：渲染正变换
 *             painterViewTransform 与点级互逆映射
 *             painterMapPointViewTransform 都从这里取 (scaleX, scaleY)，
 *             保证输入命中与渲染绘制永远同参数。
 *             比例 = viewport 宽（高）/ window 宽（高）。
 * @param window 逻辑窗口矩形（非 NULL）。
 * @param viewport 设备视口矩形（非 NULL）。
 * @param scaleX 输出 X 缩放比例。
 * @param scaleY 输出 Y 缩放比例。
 * @return window 宽或高为 0（退化）或比例非有限时返回 false。
 */
static bool painterViewFactors(const XRect* window, const XRect* viewport,
                               float* scaleX, float* scaleY)
{
    if (!window || !viewport || !scaleX || !scaleY)
        return false;
    if (window->width == 0 || window->height == 0)
        return false;
    *scaleX = (float)viewport->width / (float)window->width;
    *scaleY = (float)viewport->height / (float)window->height;
    return isfinite(*scaleX) && isfinite(*scaleY);
}

/**
 * @brief      四舍五入到最接近整数（远离零取整，正负对称）。
 * @param value 浮点值。
 * @return 最接近的整数值。
 */
static int painterViewRoundToInt(float value)
{
    return (int)(value + (value >= 0.0f ? 0.5f : -0.5f));
}

/**
 * @brief      window/viewport 点级互逆映射的公共实现（同源比例）。
 * @details    正向（toViewport=true）：设备点 = 视口原点 + (逻辑点 -
 *             窗口原点) × 比例；逆向：逻辑点 = 窗口原点 + (设备点 -
 *             视口原点) ÷ 比例。比例取自 painterViewFactors，与渲染
 *             正变换同源。任何失败路径输出恒等（out == 输入点），
 *             调用方可忽略返回值安全使用输出。
 * @param window 逻辑窗口矩形；NULL 视为退化。
 * @param viewport 设备视口矩形；NULL 视为退化。
 * @param pos 输入点；NULL 视为退化。
 * @param out 输出点（非 NULL；调用方提供存储）。
 * @param toViewport true 正向（逻辑→设备），false 逆向（设备→逻辑）。
 * @return 成功映射返回 true；退化/参数无效返回 false 且输出等于输入。
 */
static bool painterMapPointViewTransform(const XRect* window,
                                         const XRect* viewport,
                                         const XPoint* pos, XPoint* out,
                                         bool toViewport)
{
    float scaleX;
    float scaleY;
    if (!out)
        return false;
    if (pos)
        *out = *pos;
    else
    {
        out->x = 0;
        out->y = 0;
    }
    if (!pos || !window || !viewport)
        return false;
    if (!painterViewFactors(window, viewport, &scaleX, &scaleY))
        return false;
    if (toViewport)
    {
        out->x = viewport->x +
                 painterViewRoundToInt((float)(pos->x - window->x) * scaleX);
        out->y = viewport->y +
                 painterViewRoundToInt((float)(pos->y - window->y) * scaleY);
    }
    else
    {
        out->x = window->x +
                 painterViewRoundToInt((float)(pos->x - viewport->x) / scaleX);
        out->y = window->y +
                 painterViewRoundToInt((float)(pos->y - viewport->y) / scaleY);
    }
    return true;
}

/**
 * @brief      构造保存状态中的 window/viewport 视图矩阵。
 * @details    逻辑坐标先经过世界矩阵，再经过此处返回的视图矩阵，等价于
 *             Qt 的 window/viewport 转换。比例取自 painterViewFactors，
 *             与点级互逆映射同源同参数。
 * @param state 绘制状态。
 * @param out 输出视图矩阵。
 * @return 状态有效且窗口尺寸非零时返回 true。
 */
static bool painterViewTransform(const XPainterState* state,
                                 XImageTransform* out)
{
    float scaleX;
    float scaleY;
    if (!state || !out)
        return false;
    *out = g_painterIdentityTransform;
    if (!state->m_viewTransformEnabled)
        return true;
    if (!painterViewFactors(&state->m_window, &state->m_viewport,
                            &scaleX, &scaleY))
        return false;
    out->m11 = scaleX;
    out->m22 = scaleY;
    out->dx = (float)state->m_viewport.x -
              (float)state->m_window.x * scaleX;
    out->dy = (float)state->m_viewport.y -
              (float)state->m_window.y * scaleY;
    return isfinite(out->dx) && isfinite(out->dy);
}

/**
 * @brief      恢复当前绘制设备的默认 window/viewport 状态。
 * @param self 绘制器指针，必须已绑定设备。
 * @note       图像设备的默认矩形等于图像边界；图片录制设备没有固定边界，
 *             保持零矩形。这与 QPainter 按 QPaintDevice metric 初始化的方式
 *             对齐。
 */
static void painterResetViewTransform(XPainter* self)
{
    int width = 0;
    int height = 0;
    if (!self)
        return;
    if (self->m_deviceKind == XPainterDevice_Image && self->m_image)
    {
        width = XImage_width(self->m_image);
        height = XImage_height(self->m_image);
    }
    self->m_state.m_window.x = 0;
    self->m_state.m_window.y = 0;
    self->m_state.m_window.width = width;
    self->m_state.m_window.height = height;
    self->m_state.m_viewport = self->m_state.m_window;
    self->m_state.m_viewTransformEnabled = false;
}
#endif /* XPAINTER_VIEW_TRANSFORM_ON */

/**
 * @brief      取得当前实际参与绘制的组合变换。
 * @details    世界矩阵关闭时先替换为单位矩阵；随后在视图变换启用时右乘
 *             window/viewport 矩阵，使逻辑坐标按“世界坐标后视图坐标”的
 *             顺序映射到设备坐标，等价于 Qt 的 worldMatrix * viewTransform。
 * @param state 绘制状态。
 * @param out 输出组合矩阵。
 * @return 可构造有效矩阵返回 true；退化 window 返回 false。
 */
static XImageTransform painterScale(float sx, float sy);

/* [2026-11-23 性能] 有效变换结果缓存（绘制单线程，文件级）：
   painterEffectiveTransform 在原语热路径每帧调用 ~1800 次，每次含
   view 变换构造（两次浮点除法）+ 1~2 次 3x3 矩阵乘法；同一控件绘制内
   这些输入通常恒定（采样：painterMatrixMultiply 6.4% + 函数本体
   4.6%）。键 = 函数读取的全部输入（world 矩阵 9 字段、window/viewport、
   dpr、两个开关位），任一变化即重算——不做失效钩子，避免漏挂 setter。 */
static struct
{
    float m11, m12, m21, m22, dx, dy, m13, m23, m33;
    int winX, winY, winW, winH;
    int vpX, vpY, vpW, vpH;
    float dpr;
    int worldEnabled;
    int viewEnabled;
    XImageTransform m_result;
    bool m_valid;
} g_painterEffXformCache;

static bool painterEffectiveTransform(const XPainterState* state,
                                      XImageTransform* out)
{
#if XPAINTER_VIEW_TRANSFORM_ON
    XImageTransform view;
#endif
    bool worldEnabled;
    int viewEnabled;
    if (!state || !out)
        return false;
#if XPAINTER_WORLD_MATRIX_ON
    worldEnabled = state->m_worldMatrixEnabled;
#else
    worldEnabled = true;
#endif
    viewEnabled = state->m_viewTransformEnabled ? 1 : 0;
    if (g_painterEffXformCache.m_valid &&
        state->m_transform.m11 == g_painterEffXformCache.m11 &&
        state->m_transform.m12 == g_painterEffXformCache.m12 &&
        state->m_transform.m21 == g_painterEffXformCache.m21 &&
        state->m_transform.m22 == g_painterEffXformCache.m22 &&
        state->m_transform.dx == g_painterEffXformCache.dx &&
        state->m_transform.dy == g_painterEffXformCache.dy &&
        state->m_transform.m13 == g_painterEffXformCache.m13 &&
        state->m_transform.m23 == g_painterEffXformCache.m23 &&
        state->m_transform.m33 == g_painterEffXformCache.m33 &&
        state->m_window.x == g_painterEffXformCache.winX &&
        state->m_window.y == g_painterEffXformCache.winY &&
        state->m_window.width == g_painterEffXformCache.winW &&
        state->m_window.height == g_painterEffXformCache.winH &&
        state->m_viewport.x == g_painterEffXformCache.vpX &&
        state->m_viewport.y == g_painterEffXformCache.vpY &&
        state->m_viewport.width == g_painterEffXformCache.vpW &&
        state->m_viewport.height == g_painterEffXformCache.vpH &&
        state->m_devicePixelRatio == g_painterEffXformCache.dpr &&
        (worldEnabled ? 1 : 0) == g_painterEffXformCache.worldEnabled &&
        viewEnabled == g_painterEffXformCache.viewEnabled)
    {
        *out = g_painterEffXformCache.m_result;
        return true;
    }
#if XPAINTER_WORLD_MATRIX_ON
    if (!state->m_worldMatrixEnabled)
        *out = g_painterIdentityTransform;
    else
#endif /* XPAINTER_WORLD_MATRIX_ON */
        *out = state->m_transform;
#if XPAINTER_VIEW_TRANSFORM_ON
    if (!painterViewTransform(state, &view))
        return false;
    *out = painterMatrixMultiply(out, &view);
#endif /* XPAINTER_VIEW_TRANSFORM_ON */
    /* DPR 基础变换（Qt qpainter.cpp:626-643 updateMatrix：hidpiScaleTransform
     * 乘在 world/view 之后、由设备元数据驱动，save/restore/setTransform
     * 均不可擦除；dpr=1 时恒等矩阵乘法免掉——旧链逐位零回归）。 */
    if (state->m_devicePixelRatio != 1.0f)
    {
        XImageTransform dpr;
        dpr = painterScale(state->m_devicePixelRatio,
                           state->m_devicePixelRatio);
        *out = painterMatrixMultiply(out, &dpr);
    }
    g_painterEffXformCache.m11 = state->m_transform.m11;
    g_painterEffXformCache.m12 = state->m_transform.m12;
    g_painterEffXformCache.m21 = state->m_transform.m21;
    g_painterEffXformCache.m22 = state->m_transform.m22;
    g_painterEffXformCache.dx = state->m_transform.dx;
    g_painterEffXformCache.dy = state->m_transform.dy;
    g_painterEffXformCache.m13 = state->m_transform.m13;
    g_painterEffXformCache.m23 = state->m_transform.m23;
    g_painterEffXformCache.m33 = state->m_transform.m33;
    g_painterEffXformCache.winX = state->m_window.x;
    g_painterEffXformCache.winY = state->m_window.y;
    g_painterEffXformCache.winW = state->m_window.width;
    g_painterEffXformCache.winH = state->m_window.height;
    g_painterEffXformCache.vpX = state->m_viewport.x;
    g_painterEffXformCache.vpY = state->m_viewport.y;
    g_painterEffXformCache.vpW = state->m_viewport.width;
    g_painterEffXformCache.vpH = state->m_viewport.height;
    g_painterEffXformCache.dpr = state->m_devicePixelRatio;
    g_painterEffXformCache.worldEnabled = worldEnabled ? 1 : 0;
    g_painterEffXformCache.viewEnabled = viewEnabled;
    g_painterEffXformCache.m_result = *out;
    g_painterEffXformCache.m_valid = true;
    return true;
}

/**
 * @brief      取得查询用的世界/视图组合矩阵。
 * @details    对标 QPainter::combinedTransform：保留的世界矩阵始终参与
 *             查询，不受 worldMatrixEnabled 状态影响。
 */
static bool painterCombinedTransform(const XPainterState* state,
                                     XImageTransform* out)
{
#if XPAINTER_VIEW_TRANSFORM_ON
    XImageTransform view;
#endif
    if (!state || !out)
        return false;
    *out = state->m_transform;
#if XPAINTER_VIEW_TRANSFORM_ON
    if (!painterViewTransform(state, &view))
        return false;
    *out = painterMatrixMultiply(out, &view);
#endif /* XPAINTER_VIEW_TRANSFORM_ON */
    /* 与 painterEffectiveTransform 同口径：DPR 基础变换末端折入
       （Qt combinedTransform = world × view × hidpiScaleTransform，
       qpainter.cpp:7993）。 */
    if (state->m_devicePixelRatio != 1.0f)
    {
        XImageTransform dpr;
        dpr = painterScale(state->m_devicePixelRatio,
                           state->m_devicePixelRatio);
        *out = painterMatrixMultiply(out, &dpr);
    }
    return true;
}

/**
 * @brief      构造平移矩阵。
 * @param dx X 方向平移量。
 * @param dy Y 方向平移量。
 * @return 平移矩阵。
 */
static XImageTransform painterTranslation(float dx, float dy)
{
    XImageTransform t;
    XMemset(&t, 0, sizeof(t));
    t.m11 = 1.0f;
    t.m22 = 1.0f;
    t.m33 = 1.0f;
    t.dx = dx;
    t.dy = dy;
    return t;
}

/**
 * @brief      构造缩放矩阵。
 * @param sx X 方向缩放系数。
 * @param sy Y 方向缩放系数。
 * @return 缩放矩阵。
 */
static XImageTransform painterScale(float sx, float sy)
{
    XImageTransform t;
    XMemset(&t, 0, sizeof(t));
    t.m11 = sx;
    t.m22 = sy;
    t.m33 = 1.0f;
    return t;
}

/**
 * @brief      构造旋转矩阵（角度制，顺时针为正）。
 * @param degrees 旋转角度。
 * @return 旋转矩阵。
 */
static XImageTransform painterRotation(float degrees)
{
    float radians = degrees * XPAINTER_DEG_TO_RAD;
    float cosine = cosf(radians);
    float sine = sinf(radians);
    XImageTransform t;
    XMemset(&t, 0, sizeof(t));
    t.m11 = cosine;
    t.m21 = -sine;
    t.m12 = sine;
    t.m22 = cosine;
    t.m33 = 1.0f;
    return t;
}

/**
 * @brief      构造切变矩阵。
 * @param sh 水平剪切系数。
 * @param sv 垂直剪切系数。
 * @return 切变矩阵。
 */
static XImageTransform painterShear(float sh, float sv)
{
    XImageTransform t;
    XMemset(&t, 0, sizeof(t));
    t.m11 = 1.0f;
    t.m21 = sh;
    t.m12 = sv;
    t.m22 = 1.0f;
    t.m33 = 1.0f;
    return t;
}

/**
 * @brief      把浮点数四舍五入为 int（越界夹到 int 极值）。
 * @param value 浮点数值。
 * @return 四舍五入后的整数。
 * @note       [2026-11-23 性能] 热路径（每帧数万次：线段端点、文本定位、
 *             图像矩形）原先每次都进 CRT 的 isfinite + floorf（实测
 *             采样里 painterRound→ucrtbase 占 ~2% CPU）。有限且在安全
 *             整数范围内的值改走无 CRT 快路：value+0.5 后 (int) 截断，
 *             负小数再自减一次即 floor（float→int→float 比较精确，
 *             |rounded| < 2^31 时 (float)i 严格可比）。NaN/Inf/越界仍
 *             走原 CRT 路径，逐位语义不变（越界夹到 INT_MAX/INT_MIN）。 */
static int painterRound(float value)
{
    float rounded;
    int i;
    if (value > -2000000000.0f && value < 2000000000.0f)
    {
        rounded = value + 0.5f;
        i = (int)rounded;
        if ((float)i > rounded) --i;
        return i;
    }
    if (!isfinite(value)) return 0;
    rounded = floorf(value + 0.5f);
    if (rounded > (float)INT_MAX) return INT_MAX;
    if (rounded < (float)INT_MIN) return INT_MIN;
    return (int)rounded;
}

/** @brief floor 进位不成式，并夹到 [0, maxVal]。 */
static int painterFloorClamp(float value, int maxVal)
{
    float f = floorf(value);
    if (f < 0.0f) return 0;
    if (maxVal < 0 || f > (float)maxVal) return maxVal < 0 ? 0 : maxVal;
    return (int)f;
}

/** @brief ceil 进位成式，并夹到 [0, maxVal]。 */
static int painterCeilClamp(float value, int maxVal)
{
    float c = ceilf(value);
    if (c < 0.0f) return 0;
    if (maxVal < 0 || c > (float)maxVal) return maxVal < 0 ? 0 : maxVal;
    return (int)c;
}

/**
 * @brief 把浮点像素边界转换为首尾像素下标。
 * @details Qt 光栅填充按像素中心采样，边界交点落在像素中心时按覆盖像素
 *          处理；因此首个像素为 ceil(left - 0.5)，末个像素为
 *          floor(right - 0.5)。轴对齐整数矩形自然保持右侧排他。
 *          该辅助函数统一处理负坐标、非有限值和 int 边界，避免扫描线
 *          在整数右边界多填充一个像素。
 * @param left  覆盖区间左边界。
 * @param right 覆盖区间右边界（排他）。
 * @param outFirst 输出首个像素下标。
 * @param outLast 输出末个像素下标。
 * @return 区间有效且至少覆盖一个像素时返回 true。
 */
static bool painterSpanPixelRange(float left, float right,
                                  int* outFirst, int* outLast)
{
    float first;
    float last;
    if (!outFirst || !outLast || !isfinite(left) || !isfinite(right) ||
        !(right > left))
        return false;
    first = ceilf(left - 0.5f);
    last = floorf(right - 0.5f);
    if (!isfinite(first) || !isfinite(last) || first > last)
        return false;
    if (first > (float)INT_MAX) *outFirst = INT_MAX;
    else if (first < (float)INT_MIN) *outFirst = INT_MIN;
    else *outFirst = (int)first;
    if (last > (float)INT_MAX) *outLast = INT_MAX;
    else if (last < (float)INT_MIN) *outLast = INT_MIN;
    else *outLast = (int)last;
    return *outFirst <= *outLast;
}

/* 移位半像素约定（像素 px 覆盖 [px-0.5, px+0.5)）的像素范围：覆盖
   光栅器（painterGlyphContoursAlphaCoverage，路径填充/裁剪掩码用）的
   子采样点位于 px-0.5+(i+0.5)/subdiv，与 painterSpanPixelRange
   的中心约定差半像素——右端若按中心约定取整，末端含大量覆盖的像素列
   会被整列丢弃（细笔画在特定字号下消失，如 14px"件"竖笔）。右端放宽
   一像素；多出的列由逐子采样精确测试过滤（0 覆盖像素跳过），只多测
   不会错画。 */
static bool painterSpanPixelRangeHalfOpen(float left, float right,
                                          int* outFirst, int* outLast)
{
    if (!painterSpanPixelRange(left, right, outFirst, outLast))
        return false;
    if (*outLast < INT_MAX) *outLast += 1;
    return *outFirst <= *outLast;
}

#if XPAINTER_CLIP_ON
/** @brief 向下取整并饱和到 int 范围。 */
static int painterFloorInt(float value)
{
    float result;
    if (!isfinite(value)) return 0;
    result = floorf(value);
    if (result > (float)INT_MAX) return INT_MAX;
    if (result < (float)INT_MIN) return INT_MIN;
    return (int)result;
}

/** @brief 向上取整并饱和到 int 范围。 */
static int painterCeilInt(float value)
{
    float result;
    if (!isfinite(value)) return 0;
    result = ceilf(value);
    if (result > (float)INT_MAX) return INT_MAX;
    if (result < (float)INT_MIN) return INT_MIN;
    return (int)result;
}
#endif /* XPAINTER_CLIP_ON */

/** @brief 把 [0,1] 不透明度换算成 0~255 字节值。 */
static uint8_t painterOpacityByte(float opacity)
{
    if (opacity >= 1.0f) return 255;
    if (opacity <= 0.0f) return 0;
    return (uint8_t)(opacity * 255.0f + 0.5f);
}

/**
 * @brief      把指定颜色按 8 位不透明度缩放 Alpha 分量。
 * @param color ARGB32 颜色。
 * @param opacity 0~255 不透明度字节。
 * @return 缩放后的 ARGB32 颜色。
 */
static uint32_t painterApplyOpacityByte(uint32_t color, uint8_t opacity)
{
    unsigned alpha = (color >> 24) & 255u;
    unsigned scaled;
    if (opacity == 255u) return color;
    scaled = (alpha * (unsigned)opacity + 127u) / 255u;
    if (scaled > 255u) scaled = 255u;
    return (color & 0x00ffffffu) | ((uint32_t)scaled << 24);
}

/**
 * @brief      把指定颜色按浮点不透明度缩放 Alpha 分量。
 * @param color ARGB32 颜色。
 * @param opacity 0.0~1.0 不透明度。
 * @return 缩放后的 ARGB32 颜色。
 */
static uint32_t painterApplyOpacity(uint32_t color, float opacity)
{
    /* [2026-11-23 性能] opacity>=1 时字节档恒 255 ⇒ 颜色原样返回
       （painterApplyOpacityByte 对 255 直返）。热路径每原语调用一次，
       省一次浮点乘加与整数除法。 */
    if (opacity >= 1.0f) return color;
    return painterApplyOpacityByte(color, painterOpacityByte(opacity));
}

/**
 * @brief      变换矩形四个角点并求设备空间包围盒。
 * @param matrix 变换矩阵指针。
 * @param rect 源矩形指针。
 * @param minX/minY/maxX/maxY 输出包围盒（可空）。
 * @return 全部角点可映射返回 true。
 */
static bool painterMapRectCorners(const XImageTransform* matrix, const XRect* rect,
                                  float* minX, float* minY,
                                  float* maxX, float* maxY)
{
    float xs[4];
    float ys[4];
    bool first = true;
    int i;
    if (!matrix || !rect) return false;
    xs[0] = (float)rect->x;
    xs[1] = (float)rect->x + (float)rect->width;
    xs[2] = (float)rect->x;
    xs[3] = (float)rect->x + (float)rect->width;
    ys[0] = (float)rect->y;
    ys[1] = (float)rect->y;
    ys[2] = (float)rect->y + (float)rect->height;
    ys[3] = (float)rect->y + (float)rect->height;
    for (i = 0; i < 4; ++i)
    {
        float fx;
        float fy;
        if (!painterMapPoint(matrix, (float)xs[i], (float)ys[i], &fx, &fy))
            return false;
        if (first)
        {
            if (minX) *minX = fx;
            if (minY) *minY = fy;
            if (maxX) *maxX = fx;
            if (maxY) *maxY = fy;
            first = false;
        }
        else
        {
            if (minX && fx < *minX) *minX = fx;
            if (maxX && fx > *maxX) *maxX = fx;
            if (minY && fy < *minY) *minY = fy;
            if (maxY && fy > *maxY) *maxY = fy;
        }
    }
    return true;
}

/* ========== 状态栈（save/restore） ========== */

#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
/**
 * @brief      比较两个已初始化区域的逻辑内容。
 * @details    XRegion_copy() 无返回值；当扩容失败时会保留旧输出，状态栈
 *             必须据此拒绝一次不完整的 save()，避免保存的其他状态与裁剪
 *             区域不匹配。
 */
static bool painterRegionsEqual(const XRegion* lhs, const XRegion* rhs)
{
    if (!lhs || !rhs || lhs->count < 0 || rhs->count < 0 ||
        lhs->count != rhs->count)
        return false;
    if (lhs->count == 0) return true;
    if (!lhs->rects || !rhs->rects) return false;
    return XMemcmp(lhs->rects, rhs->rects,
                  (size_t)lhs->count * sizeof(XRect)) == 0;
}
#endif /* XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON */

/**
 * @brief      压入当前状态到状态栈（内部维护动态数组）。
 * @param self 绘制器指针。
 * @return 压栈成功返回 true；内存不足返回 false。
 */
static bool painterStatePush(XPainter* self)
{
    int newCapacity;
    /* 声明守卫与赋值处同式：区域扩容（CLIP_REGION_ON）与路径指针
       扩容清空（PATH_ON）两处使用任一开启即需声明。 */
#if XPAINTER_CLIP_ON && (XPAINTER_CLIP_REGION_ON || XPAINTER_PATH_ON)
    int oldCapacity;
#endif /* XPAINTER_CLIP_ON && (XPAINTER_CLIP_REGION_ON || XPAINTER_PATH_ON) */
    XPainterState* newStack;
    if (!self) return false;
    if (!self->m_stateStack)
    {
        newStack = (XPainterState*)XMalloc_System(
            sizeof(XPainterState) * (size_t)XPAINTER_STATE_INITIAL_CAPACITY);
        if (!newStack) return false;
        self->m_stateStack = newStack;
        self->m_stateCapacity = XPAINTER_STATE_INITIAL_CAPACITY;
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
        {
            int i;
            for (i = 0; i < self->m_stateCapacity; ++i)
                XRegion_init(&self->m_stateStack[i].m_clipRegion);
        }
#endif /* XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON */
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
        {
            int i;
            for (i = 0; i < self->m_stateCapacity; ++i)
                self->m_stateStack[i].m_clipPath = NULL;
        }
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
    }
    else if (self->m_stateCount >= self->m_stateCapacity)
    {
        /* oldCapacity 同时服务区域扩容初始化（CLIP_REGION_ON）与路径
           指针扩容清空（PATH_ON）两处使用，声明须覆盖两者，否则
           CLIP_REGION_ON=0 + PATH_ON=1 组合下未声明（既有缺陷）。 */
#if XPAINTER_CLIP_ON && (XPAINTER_CLIP_REGION_ON || XPAINTER_PATH_ON)
        oldCapacity = self->m_stateCapacity;
#endif /* XPAINTER_CLIP_ON && (XPAINTER_CLIP_REGION_ON || XPAINTER_PATH_ON) */
        newCapacity = self->m_stateCapacity * 2;
        newStack = (XPainterState*)XRealloc_System(
            self->m_stateStack, sizeof(XPainterState) * (size_t)newCapacity);
        if (!newStack) return false;
        self->m_stateStack = newStack;
        self->m_stateCapacity = newCapacity;
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
        {
            int i;
            for (i = oldCapacity; i < newCapacity; ++i)
                XRegion_init(&self->m_stateStack[i].m_clipRegion);
        }
#endif /* XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON */
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
        {
            int i;
            for (i = oldCapacity; i < newCapacity; ++i)
                self->m_stateStack[i].m_clipPath = NULL;
        }
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
    }
    {
        XFont fontCopy;
        XPainterState* saved = &self->m_stateStack[self->m_stateCount];
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
        /* 栈槽在首次使用或上次 restore() 后仍保留自己的区域容量；先
           暂存它，避免状态结构体赋值覆盖掉这块可复用存储。 */
        XRegion reusableRegion = saved->m_clipRegion;
#endif /* XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON */
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
        /* 裁剪路径为堆对象指针：先暂存槽位旧路径，结构体赋值后为当前
           状态的路径建立独立深拷贝（对标 Qt QPainterState 保存完整
           clipPath；浅拷贝会导致双重释放）。 */
        XPainterPath* slotClipPath = saved->m_clipPath;
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
        *saved = self->m_state;
        XFont_init(&fontCopy);
        XClassCopy(&fontCopy, &saved->m_font);
        saved->m_font = fontCopy;
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
        saved->m_clipPath = NULL;
        if (self->m_state.m_clipPath)
        {
            saved->m_clipPath =
                (XPainterPath*)XMalloc_System(sizeof(XPainterPath));
            if (saved->m_clipPath)
                XPainterPath_init(saved->m_clipPath);
            if (!saved->m_clipPath ||
                !xpainterPathCopy(saved->m_clipPath,
                                  self->m_state.m_clipPath))
            {
                /* 与区域拷贝失败同口径：拒绝一次不完整的 save()。
                   saved->m_font 已由本次保存初始化，先释放。 */
                if (saved->m_clipPath)
                {
                    XPainterPath_deinit(saved->m_clipPath);
                    XFree_System(saved->m_clipPath);
                    saved->m_clipPath = NULL;
                }
                saved->m_clipPath = slotClipPath;
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
                /* 失败同样要还原槽位自有区域存储：前面对槽位的整体赋值
                   已把槽位区域浅覆盖为当前状态区域的副本，不还原会让槽
                   位原 rects 缓冲随 reusableRegion 丢失（泄漏），且
                   saved 与 m_state 的区域指针别名（释放时双重释放）。 */
                saved->m_clipRegion = reusableRegion;
#endif /* XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON */
                XClassDeinit((XClass*)&saved->m_font);
                return false;
            }
        }
        if (slotClipPath)
        {
            XPainterPath_deinit(slotClipPath);
            XFree_System(slotClipPath);
        }
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
        saved->m_clipRegion = reusableRegion;
        XRegion_copy(&self->m_state.m_clipRegion, &saved->m_clipRegion);
        if (!painterRegionsEqual(&self->m_state.m_clipRegion,
                                 &saved->m_clipRegion))
        {
            /* XRegion_copy() 保留旧 out 内容时，不能把这次保存计入栈深度；
               saved->m_font 已由本次保存初始化，先释放其独立字符串副本。 */
            XClassDeinit((XClass*)&saved->m_font);
            return false;
        }
#endif /* XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON */
    }
    ++self->m_stateCount;
    return true;
}

/**
 * @brief      从状态栈弹出最近一次保存的状态并恢复。
 * @param self 绘制器指针。
 */
static void painterStatePop(XPainter* self)
{
    if (!self || self->m_stateCount <= 0) return;
    --self->m_stateCount;
    XClassDeinit((XClass*)&self->m_state.m_font);
    {
        XFont fontCopy;
        XPainterState* saved = &self->m_stateStack[self->m_stateCount];
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
        XRegion currentRegion = self->m_state.m_clipRegion;
#endif /* XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON */
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
        /* 与区域相同的所有权交换：当前状态路径指针先摘下（随后归还
           栈槽复用），弹出状态路径深拷贝回当前状态——两次 save() 间
           修改路径不会穿透到已保存副本（对标 Qt restore 恢复 clipPath）。 */
        XPainterPath* currentClipPath = self->m_state.m_clipPath;
        XPainterPath* restoredClipPath = NULL;
        if (saved->m_clipPath)
        {
            restoredClipPath =
                (XPainterPath*)XMalloc_System(sizeof(XPainterPath));
            if (restoredClipPath)
                XPainterPath_init(restoredClipPath);
            if (restoredClipPath &&
                xpainterPathCopy(restoredClipPath, saved->m_clipPath))
            {
                /* 拷贝成功。 */
            }
            else
            {
                /* 内存不足：放弃路径裁剪（不裁=不吞内容，保守降级），
                   避免共享指针引发双重释放。 */
                if (restoredClipPath)
                {
                    XPainterPath_deinit(restoredClipPath);
                    XFree_System(restoredClipPath);
                }
                restoredClipPath = NULL;
            }
        }
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
        XFont_init(&fontCopy);
        XClassCopy(&fontCopy, &saved->m_font);
        self->m_state = *saved;
        self->m_state.m_font = fontCopy;
        XClassDeinit((XClass*)&saved->m_font);
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
        self->m_state.m_clipPath = restoredClipPath;
        saved->m_clipPath = currentClipPath;
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
        /* restore() 弹出的区域转移给当前状态；当前状态原有区域放回
           栈槽，两个对象都保持已分配容量，供后续 save() 继续复用。 */
        saved->m_clipRegion = currentRegion;
#endif /* XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON */
    }
}

/**
 * @brief      释放状态栈中已经初始化的资源。
 * @details    区域槽在容量扩展时全部初始化；字体只在活动栈槽中初始化。
 *             该函数不重置当前绘制状态，供 end()/deinit() 分别决定后续
 *             是恢复默认状态还是直接销毁对象。
 */
static void painterStateStackRelease(XPainter* self)
{
    int i;
    if (!self) return;
    if (!self->m_stateStack)
    {
        self->m_stateCount = 0;
        self->m_stateCapacity = 0;
        return;
    }
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
    for (i = 0; i < self->m_stateCapacity; ++i)
        XRegion_deinit(&self->m_stateStack[i].m_clipRegion);
#endif /* XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON */
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
    for (i = 0; i < self->m_stateCapacity; ++i)
    {
        if (self->m_stateStack[i].m_clipPath)
        {
            XPainterPath_deinit(self->m_stateStack[i].m_clipPath);
            XFree_System(self->m_stateStack[i].m_clipPath);
            self->m_stateStack[i].m_clipPath = NULL;
        }
    }
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
    for (i = 0; i < self->m_stateCount; ++i)
        XClassDeinit((XClass*)&self->m_stateStack[i].m_font);
    XFree_System(self->m_stateStack);
    self->m_stateStack = NULL;
    self->m_stateCount = 0;
    self->m_stateCapacity = 0;
}

/* ========== 软件光栅后端 ========== */

/** @brief 8 位分量相乘并按 255 四舍五入。 */
static unsigned painterMul255(unsigned a, unsigned b)
{
    return (a * b + 127u) / 255u;
}

/** @brief 把预乘分量还原为普通 8 位颜色分量。 */
static unsigned painterUnpremultiply(unsigned value, unsigned alpha)
{
    unsigned result;
    if (alpha == 0u) return 0u;
    result = (value * 255u + alpha / 2u) / alpha;
    return result > 255u ? 255u : result;
}

/** @brief 计算 SVG 1.2 混合模式的单通道 B(Cs,Cd) 值。 */
static unsigned painterBlendChannel(unsigned source, unsigned destination,
                                    XPainterCompositionMode mode)
{
    unsigned value;
    switch (mode)
    {
        case XPainterCompositionMode_Multiply:
            return painterMul255(source, destination);
        case XPainterCompositionMode_Screen:
            return 255u - painterMul255(255u - source, 255u - destination);
        case XPainterCompositionMode_Overlay:
            return destination < 128u
                ? painterMul255(source, destination * 2u)
                : 255u - painterMul255(255u - source, (255u - destination) * 2u);
        case XPainterCompositionMode_Darken:
            return source < destination ? source : destination;
        case XPainterCompositionMode_Lighten:
            return source > destination ? source : destination;
        case XPainterCompositionMode_ColorDodge:
            if (source >= 255u) return 255u;
            value = destination * 255u / (255u - source);
            return value > 255u ? 255u : value;
        case XPainterCompositionMode_ColorBurn:
            if (source == 0u) return 0u;
            value = (255u - destination) * 255u / source;
            return value >= 255u ? 0u : 255u - value;
        case XPainterCompositionMode_HardLight:
            return source < 128u
                ? painterMul255(source * 2u, destination)
                : 255u - painterMul255((255u - source) * 2u,
                                       255u - destination);
        case XPainterCompositionMode_SoftLight:
        {
            float s = (float)source / 255.0f;
            float d = (float)destination / 255.0f;
            float result;
            if (s <= 0.5f)
                result = d - (1.0f - 2.0f * s) * d * (1.0f - d);
            else
            {
                float g = d <= 0.25f
                    ? ((16.0f * d - 12.0f) * d + 4.0f) * d
                    : (float)sqrt(d);
                result = d + (2.0f * s - 1.0f) * (g - d);
            }
            value = (unsigned)(result * 255.0f + 0.5f);
            return value > 255u ? 255u : value;
        }
        case XPainterCompositionMode_Difference:
            return source > destination ? source - destination : destination - source;
        case XPainterCompositionMode_Exclusion:
            value = source + destination - 2u * painterMul255(source, destination);
            return value > 255u ? 255u : value;
        default:
            return source;
    }
}

/**
 * @brief 按 Qt QPainter::CompositionMode 合成一个 ARGB32 像素。
 * @details 输入是 XImage 的非预乘 ARGB；内部转为预乘分量，按
 *          Porter-Duff 因子或 SVG 混合函数计算，再还原为普通颜色。
 */
static uint32_t painterComposeColor(uint32_t source, uint32_t destination,
                                    XPainterCompositionMode mode)
{
    unsigned sa = (source >> 24) & 255u;
    unsigned sr = (source >> 16) & 255u;
    unsigned sg = (source >> 8) & 255u;
    unsigned sb = source & 255u;
    unsigned da = (destination >> 24) & 255u;
    unsigned dr = (destination >> 16) & 255u;
    unsigned dg = (destination >> 8) & 255u;
    unsigned db = destination & 255u;
    unsigned outA;
    unsigned outR;
    unsigned outG;
    unsigned outB;
    unsigned spR = painterMul255(sr, sa);
    unsigned spG = painterMul255(sg, sa);
    unsigned spB = painterMul255(sb, sa);
    unsigned dpR = painterMul255(dr, da);
    unsigned dpG = painterMul255(dg, da);
    unsigned dpB = painterMul255(db, da);
    unsigned factorSource;
    unsigned factorDestination;

    /* Qt RasterOp 模式直接对完整 ARGB32 位模式运算，不经过
       Porter-Duff 的预乘/反预乘流程。 */
    switch (mode)
    {
        case XPainterCompositionMode_RasterOp_SourceOrDestination:
            return source | destination;
        case XPainterCompositionMode_RasterOp_SourceAndDestination:
            return source & destination;
        case XPainterCompositionMode_RasterOp_SourceXorDestination:
            return source ^ destination;
        case XPainterCompositionMode_RasterOp_NotSourceAndNotDestination:
            return (uint32_t)(~source & ~destination);
        case XPainterCompositionMode_RasterOp_NotSourceOrNotDestination:
            return (uint32_t)(~source | ~destination);
        case XPainterCompositionMode_RasterOp_NotSourceXorDestination:
            /* QPainter 文档定义为 ((NOT source) XOR destination)。 */
            return (uint32_t)((~source) ^ destination);
        case XPainterCompositionMode_RasterOp_NotSource:
            return (uint32_t)(~source);
        case XPainterCompositionMode_RasterOp_NotSourceAndDestination:
            return (uint32_t)(~source & destination);
        case XPainterCompositionMode_RasterOp_SourceAndNotDestination:
            return (uint32_t)(source & ~destination);
        case XPainterCompositionMode_RasterOp_NotSourceOrDestination:
            return (uint32_t)(~source | destination);
        case XPainterCompositionMode_RasterOp_SourceOrNotDestination:
            return (uint32_t)(source | ~destination);
        case XPainterCompositionMode_RasterOp_ClearDestination:
            return 0u;
        case XPainterCompositionMode_RasterOp_SetDestination:
            return 0xffffffffu;
        case XPainterCompositionMode_RasterOp_NotDestination:
            return (uint32_t)(~destination);
        default:
            break;
    }

    /* 这三个模式在 Qt 光栅引擎中是逐像素的直接结果，不应因预乘与
       反预乘往返而改变半透明颜色。 */
    if (mode == XPainterCompositionMode_Clear)
        return 0u;
    if (mode == XPainterCompositionMode_Source)
        return source;
    if (mode == XPainterCompositionMode_Destination)
        return destination;
    if (mode == XPainterCompositionMode_SourceOver && sa == 0u)
        return destination;
    if (mode == XPainterCompositionMode_SourceOver && da == 0u)
        return source;
    if (mode == XPainterCompositionMode_SourceOver && sa == 255u)
        return source; /* 不透明源 SourceOver：factorDestination=0 使
                          out 恒等于源（含 alpha=255），通用分支可证。
                          斜线 Bresenham/散点弦线等逐像素路径的主力
                          快捷分支。 */

    if (mode >= XPainterCompositionMode_Multiply &&
        mode <= XPainterCompositionMode_Exclusion)
    {
        unsigned common = painterMul255(sa, da);
        unsigned blendR = painterBlendChannel(sr, dr, mode);
        unsigned blendG = painterBlendChannel(sg, dg, mode);
        unsigned blendB = painterBlendChannel(sb, db, mode);
        unsigned outPR = painterMul255(spR, 255u - da) +
                         painterMul255(dpR, 255u - sa) +
                         painterMul255(common, blendR);
        unsigned outPG = painterMul255(spG, 255u - da) +
                         painterMul255(dpG, 255u - sa) +
                         painterMul255(common, blendG);
        unsigned outPB = painterMul255(spB, 255u - da) +
                         painterMul255(dpB, 255u - sa) +
                         painterMul255(common, blendB);
        outA = sa + painterMul255(da, 255u - sa);
        outR = painterUnpremultiply(outPR, outA);
        outG = painterUnpremultiply(outPG, outA);
        outB = painterUnpremultiply(outPB, outA);
        return (outA << 24) | (outR << 16) | (outG << 8) | outB;
    }

    if (mode == XPainterCompositionMode_Plus)
    {
        outA = sa + da;
        outA = outA > 255u ? 255u : outA;
        outR = spR + dpR; outR = outR > 255u ? 255u : outR;
        outG = spG + dpG; outG = outG > 255u ? 255u : outG;
        outB = spB + dpB; outB = outB > 255u ? 255u : outB;
        outR = painterUnpremultiply(outR, outA);
        outG = painterUnpremultiply(outG, outA);
        outB = painterUnpremultiply(outB, outA);
        return (outA << 24) | (outR << 16) | (outG << 8) | outB;
    }

    switch (mode)
    {
        case XPainterCompositionMode_DestinationOver:
            factorSource = 255u - da; factorDestination = 255u; break;
        case XPainterCompositionMode_Clear:
            factorSource = 0u; factorDestination = 0u; break;
        case XPainterCompositionMode_Source:
            factorSource = 255u; factorDestination = 0u; break;
        case XPainterCompositionMode_Destination:
            factorSource = 0u; factorDestination = 255u; break;
        case XPainterCompositionMode_SourceIn:
            factorSource = da; factorDestination = 0u; break;
        case XPainterCompositionMode_DestinationIn:
            factorSource = 0u; factorDestination = sa; break;
        case XPainterCompositionMode_SourceOut:
            factorSource = 255u - da; factorDestination = 0u; break;
        case XPainterCompositionMode_DestinationOut:
            factorSource = 0u; factorDestination = 255u - sa; break;
        case XPainterCompositionMode_SourceAtop:
            factorSource = da; factorDestination = 255u - sa; break;
        case XPainterCompositionMode_DestinationAtop:
            factorSource = 255u - da; factorDestination = sa; break;
        case XPainterCompositionMode_Xor:
            factorSource = 255u - da; factorDestination = 255u - sa; break;
        case XPainterCompositionMode_SourceOver:
        default:
            factorSource = 255u; factorDestination = 255u - sa; break;
    }
    outA = painterMul255(sa, factorSource) + painterMul255(da, factorDestination);
    outR = painterMul255(spR, factorSource) + painterMul255(dpR, factorDestination);
    outG = painterMul255(spG, factorSource) + painterMul255(dpG, factorDestination);
    outB = painterMul255(spB, factorSource) + painterMul255(dpB, factorDestination);
    outR = painterUnpremultiply(outR, outA);
    outG = painterUnpremultiply(outG, outA);
    outB = painterUnpremultiply(outB, outA);
    return (outA << 24) | (outR << 16) | (outG << 8) | outB;
}

/**
 * @brief      半透明纯色矩形的整段 SourceOver 混合（预乘 ARGB32/内核格式目标）。
 * @details    与 painterComposeColor 的 SourceOver 分支逐位一致：源按
 *             其 alpha 预乘后加上按 (255-sa) 衰减的目标，目标 alpha 为
 *             255 时 outA 恒为 255、无需反预乘。目标为预乘 ARGB32 时
 *             直接按 uint32_t 行写入，绕开 XImage_setPixel 的逐像素
 *             detach/格式分派（那是面积填充 19ms/帧的主因）。
 *             目标为注册了行级内核的其它格式（RGB565 等）时按行调
 *             fillSpanBlend；入参 color 为非预乘色，两个分支内部均
 *             先按 (sr*sa+127)/255 预乘（内核契约 argbPrem 要求预乘）。
 *             无内核/未 detach 时返回 false，由调用方退回逐像素路径。
 * @param      image 目标图像（ARGB32_Premultiplied 或注册内核的格式）。
 * @param      rect  设备坐标矩形（已与裁剪求交；超出目标图像边界的部分
 *             在本函数入口按图像尺寸钳位——Qt fillRect_normalized
 *             （qpaintengine_raster.cpp:1383-1395）在混合前与设备矩形
 *             求交同口径）。
 * @param      color 源颜色（非预乘 ARGB32，已含整体透明度）。
 * @return     true 已混合（含钳位后为空的平凡情形）；false 目标格式不支持。
 */
static bool painterRaster_blendFillRect(XImage* image, const XRect* rect,
                                        uint32_t color)
{
    uint32_t sa;
    uint32_t sr;
    uint32_t sg;
    uint32_t sb;
    uint32_t ia;
    uint8_t* base;
    int bytesPerLine;
    int y;
    XRect clamped;
    int imageW;
    int imageH;
    if (!image || !rect || rect->width <= 0 || rect->height <= 0)
        return true;
    /* 图像边界钳位（Qt68 对齐扫描 2026-11-12 P0·ASan 实锤项）：调用方
     * 只保证与裁剪盒求交，裁剪盒与图像边界无包含关系（无裁剪、或把手
     * 投影类「右/下 +1px 溢出护栏缺口」几何均可达）；DPR 纯缩放分支的
     * ceilf 开边外扩再把贴图像右/下边缘的矩形顶出 1px。两条行循环与
     * 内核 fillSpanBlend 直调对此均无防御——2026-11-12 ASan/LSan 全套
     * 在 XSlider.handleGeometryFromPositionAndUpsideDown 抓到
     * heap-buffer-overflow READ（argb32_fillSpanBlend 读 dst[3] 越界
     * 3 字节 ← 本函数 ← painterRaster_fillRect ← xcs_drawSlider）。
     * 透明/不透明快路径 XImage_fillRect 内部自钳位（XImage.c:5622-5627），
     * 逐像素回退路径 painterFloorClamp/painterCeilClamp 同样限幅——
     * 本函数是唯一无边界防御的混合路径。负 x/y 同理夹 0；钳位后为空
     * 按平凡成功返回（与 Qt 空交即返回一致，不触发逐像素回退）。 */
    imageW = XImage_width(image);
    imageH = XImage_height(image);
    clamped = *rect;
    if (clamped.x < 0)
    {
        clamped.width += clamped.x;
        clamped.x = 0;
    }
    if (clamped.y < 0)
    {
        clamped.height += clamped.y;
        clamped.y = 0;
    }
    if (clamped.x + clamped.width > imageW)
        clamped.width = imageW - clamped.x;
    if (clamped.y + clamped.height > imageH)
        clamped.height = imageH - clamped.y;
    if (clamped.width <= 0 || clamped.height <= 0)
        return true;
    rect = &clamped;
    if (XImage_format(image) != XImageFormat_ARGB32_Premultiplied)
    {
#if XPAINTER_ON
        /* 对标 Skia blitter 按目标格式分派 / LVGL blend_to_rgb565：
           非预乘目标若注册了行级填充内核，则按行调 fillSpanBlend
           （源 alpha=255 时内核内部走不透明直写），整块矩形只留
           一次格式分派，绕开逐像素回退。ops 取一次存局部。 */
        {
            const XRenderKernelOps* ops =
                XRenderKernel_forFormat(XImage_format(image));
            uint8_t* kernelBase;
            int kernelBpl;
            uint32_t sa;
            if (!ops || !ops->fillSpanBlend || !XImage_isDetached(image))
                return false;
            kernelBase = XImage_bits(image);
            kernelBpl = XImage_bytesPerLine(image);
            if (!kernelBase || kernelBpl <= 0)
                return false;
            /* 内核契约（XRenderKernel.h fillSpanBlend 的 argbPrem）要求
               预乘 ARGB32 源色，而调用方传入的 effective 是
               painterApplyOpacity 只缩 alpha 的非预乘色：与下方 ARGB32
               分支的 spR=(sr*sa+127)/255 同式先预乘再传——否则 RGB565
               等目标上半透明 SourceOver 填充的源色按非预乘直入合成式
               out=src+dst*(255-sa)/255，过亮 255/sa 倍（内核分支此前
               漏了 ARGB32 分支已有的同一步）。 */
            sa = (color >> 24) & 0xffu;
            color = (color & 0xff000000u) |
                    (((((color >> 16) & 0xffu) * sa + 127u) / 255u) << 16) |
                    (((((color >> 8) & 0xffu) * sa + 127u) / 255u) << 8) |
                    ((((color) & 0xffu) * sa + 127u) / 255u);
            for (y = rect->y; y < rect->y + rect->height; ++y)
                ops->fillSpanBlend(kernelBase + (size_t)y * (size_t)kernelBpl,
                                   rect->x, rect->width, color);
            return true;
        }
#endif /* XPAINTER_ON */
        return false;
    }
    if (!XImage_isDetached(image)) return false;
    base = XImage_bits(image);
    bytesPerLine = XImage_bytesPerLine(image);
    if (!base || bytesPerLine <= 0) return false;
    sa = (color >> 24) & 0xffu;
    ia = 255u - sa;
    sr = (color >> 16) & 0xffu;
    sg = (color >> 8) & 0xffu;
    sb = color & 0xffu;
    /* 循环不变量提升 + 衰减查找表（查表与内联 (v*ia+127)/255 逐位
       等价）：源预乘分量 sp* 与「目标分量按 (255-sa) 衰减」在整帧内
       恒定，逐像素重复计算是面积系列填充的主要内循环开销。 */
    {
        uint32_t spR = (sr * sa + 127u) / 255u;
        uint32_t spG = (sg * sa + 127u) / 255u;
        uint32_t spB = (sb * sa + 127u) / 255u;
        uint32_t lutR[256];
        uint32_t lutG[256];
        uint32_t lutB[256];
        uint32_t v;
        for (v = 0; v < 256u; ++v)
        {
            lutR[v] = (v * ia + 127u) / 255u;
            lutG[v] = lutR[v];
            lutB[v] = lutR[v];
        }
    /* 逐像素语义（putPixel → painterComposeColor 的 SourceOver 分支）：
       目标以非预乘 ARGB32 读入，源/目标分量各自预乘后相加，再按结果
       alpha 反预乘写回（存储格式为预乘）。此处整行展开，逐位等价：
       - 读取：unpremultiply8(存值) 与 alpha 0/255 直通；
       - 写入：写回时重新预乘（XImage_writePixelValue 同款取整）。 */
    for (y = rect->y; y < rect->y + rect->height; ++y)
    {
        uint32_t* row = (uint32_t*)(base + (size_t)y *
                                    (size_t)bytesPerLine) + rect->x;
        int x;
        for (x = 0; x < rect->width; ++x)
        {
            uint32_t stored = row[x];
            uint32_t da = (stored >> 24u) & 0xffu;
            uint32_t dr;
            uint32_t dg;
            uint32_t db;
            uint32_t outA;
            uint32_t outR;
            uint32_t outG;
            uint32_t outB;
            /* 不透明目标：outA 恒为 sa+ia=255，写回预乘为恒等——直写。 */
            if (da == 255u)
            {
                dr = (stored >> 16u) & 0xffu;
                dg = (stored >> 8u) & 0xffu;
                db = stored & 0xffu;
                row[x] = 0xFF000000u |
                         ((spR + lutR[dr]) << 16u) |
                         ((spG + lutG[dg]) << 8u) |
                         (spB + lutB[db]);
                continue;
            }
            /* 读入目标：反预乘回非预乘分量。 */
            if (da == 0u)
            {
                dr = dg = db = 0u;
            }
            else
            {
                dr = (((stored >> 16u) & 0xffu) * 255u + da / 2u) / da;
                dg = (((stored >> 8u) & 0xffu) * 255u + da / 2u) / da;
                db = ((stored & 0xffu) * 255u + da / 2u) / da;
                if (dr > 255u) dr = 255u;
                if (dg > 255u) dg = 255u;
                if (db > 255u) db = 255u;
            }
            outA = sa + (da * ia + 127u) / 255u;
            outR = spR + lutR[dr];
            outG = spG + lutG[dg];
            outB = spB + lutB[db];
            /* 反预乘后按存储格式重新预乘写回。 */
            if (outA == 0u)
            {
                row[x] = 0u;
                continue;
            }
            if (outA != 255u)
            {
                outR = (outR * 255u + outA / 2u) / outA;
                outG = (outG * 255u + outA / 2u) / outA;
                outB = (outB * 255u + outA / 2u) / outA;
                if (outR > 255u) outR = 255u;
                if (outG > 255u) outG = 255u;
                if (outB > 255u) outB = 255u;
            }
            row[x] = (outA << 24u) |
                     (((outR * outA + 127u) / 255u) << 16u) |
                     (((outG * outA + 127u) / 255u) << 8u) |
                     ((outB * outA + 127u) / 255u);
        }
    }
    }
    return true;
}

/**
 * @brief      把单个像素输出到目标图像（含裁剪、边界和 Alpha 合成）。
 * @param self 绘制器指针。
 * @param x 目标 X 坐标（设备坐标）。
 * @param y 目标 Y 坐标（设备坐标）。
 * @param color ARGB32 源颜色（已含整体透明度缩放）。
 */



static void painterRaster_putPixel(XPainter* self, int x, int y, uint32_t color)
{
    XPainterState* state;
    uint32_t dst;
    if (!self || !self->m_image) return;
    state = &self->m_state;
#if XPAINTER_CLIP_ON
    if (state->m_hasClip)
    {
#if XPAINTER_CLIP_REGION_ON
        if (!XRegion_contains(&state->m_clipRegion, x, y))
            return;
#else
        if (state->m_clipRect.width <= 0 || state->m_clipRect.height <= 0 ||
            x < state->m_clipRect.x || y < state->m_clipRect.y ||
            x >= state->m_clipRect.x + state->m_clipRect.width ||
            y >= state->m_clipRect.y + state->m_clipRect.height)
            return;
#endif /* XPAINTER_CLIP_REGION_ON */
#if XPAINTER_PATH_ON
        /* 精确路径裁剪（对标 Qt raster 位图裁剪）：路径覆盖掩码为 0 的
           像素拒绝写入。未设置路径时 m_hasClipPath 恒为 false，此处
           仅一次布尔判定。 */
        if (state->m_hasClipPath && painterClipMaskCoverageAt(self, x, y) == 0u)
            return;
#endif /* XPAINTER_PATH_ON */
    }
#endif /* XPAINTER_CLIP_ON */
    /* 表面裁剪兜底：paintEvent 内 setClipRect(Replace) 也无法把像素
       写到表面裁剪之外（对齐 Qt systemClip 不可被控件绕过）。 */
    if (g_surfaceClipActive && self->m_image == g_surfaceClipImage &&
        (x < g_surfaceClipRect.x || y < g_surfaceClipRect.y ||
         x >= g_surfaceClipRect.x + g_surfaceClipRect.width ||
         y >= g_surfaceClipRect.y + g_surfaceClipRect.height))
        return;
    if (!XImage_valid(self->m_image, x, y)) return;
    dst = XImage_pixel(self->m_image, x, y);
    {
        /* 裁剪/区域/路径掩码/表面裁剪判定全部沿用上方既有逻辑，此处
           仅替换最终存储：非预乘目标经内核表终端存储（storePrem 内部
           压缩到目标格式），绕开 XImage_setPixel 的逐像素 detach/格式
           分派。默认 ARGB32_Premultiplied 目标不进此分支。 */
        uint32_t composed =
            painterComposeColor(color, dst, state->m_compositionMode);
#if XPAINTER_ON
        XImageFormat dstFormat = XImage_format(self->m_image);
        if (dstFormat != XImageFormat_ARGB32_Premultiplied)
        {
            const XRenderKernelOps* ops = XRenderKernel_forFormat(dstFormat);
            if (ops && ops->storePrem && XImage_isDetached(self->m_image))
            {
                /* 行基址经 XImage 扫描行 API（bits + bytesPerLine）。 */
                ops->storePrem(XImage_bits(self->m_image) +
                                   (size_t)y * (size_t)XImage_bytesPerLine(
                                       self->m_image),
                               x, composed);
                return;
            }
        }
#endif /* XPAINTER_ON */
        XImage_setPixel(self->m_image, x, y, composed);
    }
}

/**
 * @brief      Bresenham 逐像素画线。
 * @param self 绘制器指针。
 * @param x0/y0 起点（设备坐标）。
 * @param x1/y1 终点（设备坐标）。
 * @param color ARGB32 颜色。
 */
static void painterRaster_bresenham(XPainter* self, int x0, int y0,
                                    int x1, int y1, uint32_t color)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = -(y1 > y0 ? y1 - y0 : y0 - y1);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;)
    {
        painterRaster_putPixel(self, x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        {
            int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }
}

/**
 * @brief      绘制水平或垂直整数线的端点覆盖。
 * @details    Qt 光栅后端对整数轴向线按像素中心采样：FlatCap 不包含
 *             几何终点外侧像素，SquareCap 向两端延伸半个线宽，RoundCap
 *             在端点添加圆形覆盖。斜线继续使用通用 Bresenham 近似，轴向
 *             线在此单独处理可保证常用控件边框与 Qt 一致。
 * @param self 绘制器指针。
 * @param x1/y1 线段起点（设备坐标）。
 * @param x2/y2 线段终点（设备坐标）。
 * @param width 线宽（至少为 1）。
 * @param color ARGB32 颜色。
 * @return 始终返回 true；目标像素由 painterRaster_putPixel 做边界裁剪。
 */
static bool painterRaster_drawAxisLine(XPainter* self, int x1, int y1,
                                       int x2, int y2, int width,
                                       uint32_t color)
{
    int half;
    int start;
    int end;
    int crossStart;
    int crossEnd;
    int p;
    int q;
    if (!self) return false;
    if (width < 1) width = 1;
    half = width / 2;
    if (y1 == y2)
    {
        start = x1 < x2 ? x1 : x2;
        end = x1 > x2 ? x1 : x2;
#if XPAINTER_PENSTYLE_ON
        if (self->m_state.m_penCap == XPainterPenCapStyle_FlatCap)
            --end;
        else if (self->m_state.m_penCap == XPainterPenCapStyle_SquareCap)
        {
            start -= half;
            end += half;
        }
#endif /* XPAINTER_PENSTYLE_ON */
        crossStart = y1 - half;
        crossEnd = crossStart + width - 1;
#if XPAINTER_PENSTYLE_ON
        if (self->m_state.m_penCap == XPainterPenCapStyle_RoundCap)
        {
            /* 圆头分支单独栅格化有限线段，避免先画方形主体再重复
               写入同一像素；这对半透明 SourceOver 尤其重要。 */
            float radius = (float)width * 0.5f;
            int minX = (x1 < x2 ? x1 : x2) - half;
            int maxX = (x1 > x2 ? x1 : x2) + half;
            int minY = y1 - half;
            int maxY = y1 + half;
            for (p = minY; p <= maxY; ++p)
            {
                for (q = minX; q <= maxX; ++q)
                {
                    float px = (float)q + 0.5f;
                    float py = (float)p + 0.5f;
                    float nearest = px;
                    float dx;
                    float dy;
                    float distance;
                    if (nearest < (float)(x1 < x2 ? x1 : x2))
                        nearest = (float)(x1 < x2 ? x1 : x2);
                    if (nearest > (float)(x1 > x2 ? x1 : x2))
                        nearest = (float)(x1 > x2 ? x1 : x2);
                    dx = px - nearest;
                    dy = py - (float)y1;
                    distance = dx * dx + dy * dy;
                    if ((width == 1 && distance <= radius * radius + 1.0e-6f) ||
                        (width > 1 && distance < radius * radius))
                        painterRaster_putPixel(self, q, p, color);
                }
            }
            if (width == 1)
            {
                painterRaster_putPixel(self, x1, y1, color);
                painterRaster_putPixel(self, x2, y2, color);
            }
            return true;
        }
#endif /* XPAINTER_PENSTYLE_ON */
        if (((color >> 24) & 0xffu) == 255u)
        {
            int cl0 = 0;
            int ct0 = 0;
            int cr1 = XImage_width(self->m_image);
            int cb1 = XImage_height(self->m_image);
#if XPAINTER_CLIP_ON
            if (self->m_state.m_hasClip)
            {
                if (self->m_state.m_clipRect.x > cl0)
                    cl0 = self->m_state.m_clipRect.x;
                if (self->m_state.m_clipRect.y > ct0)
                    ct0 = self->m_state.m_clipRect.y;
                if (self->m_state.m_clipRect.x +
                        self->m_state.m_clipRect.width < cr1)
                    cr1 = self->m_state.m_clipRect.x +
                          self->m_state.m_clipRect.width;
                if (self->m_state.m_clipRect.y +
                        self->m_state.m_clipRect.height < cb1)
                    cb1 = self->m_state.m_clipRect.y +
                          self->m_state.m_clipRect.height;
            }
#endif /* XPAINTER_CLIP_ON */
            if (g_surfaceClipActive && self->m_image == g_surfaceClipImage)
            {
                if (g_surfaceClipRect.x > cl0) cl0 = g_surfaceClipRect.x;
                if (g_surfaceClipRect.y > ct0) ct0 = g_surfaceClipRect.y;
                if (g_surfaceClipRect.x + g_surfaceClipRect.width < cr1)
                    cr1 = g_surfaceClipRect.x + g_surfaceClipRect.width;
                if (g_surfaceClipRect.y + g_surfaceClipRect.height < cb1)
                    cb1 = g_surfaceClipRect.y + g_surfaceClipRect.height;
            }
            /* 不透明色按行整段填充（p 为 y、q 为 x）：网格线/轴线/
               边框高频场景，免逐像素 putPixel 的重复裁剪判定与合成。 */
            for (p = crossStart; p <= crossEnd; ++p)
            {
                int s = start;
                int e = end;
                XRect span;
                if (p < ct0 || p >= cb1) continue;
                if (s < cl0) s = cl0;
                if (e >= cr1) e = cr1 - 1;
                if (s > e) continue;
                span.x = s;
                span.y = p;
                span.width = e - s + 1;
                span.height = 1;
                XImage_fillRect(self->m_image, &span, color);
            }
            return true;
        }
        for (p = crossStart; p <= crossEnd; ++p)
            for (q = start; q <= end; ++q)
                painterRaster_putPixel(self, q, p, color);
        return true;
    }
    /* 垂直线：交换 x/y 后复用完全相同的覆盖规则。 */
    if (x1 == x2)
    {
        start = y1 < y2 ? y1 : y2;
        end = y1 > y2 ? y1 : y2;
#if XPAINTER_PENSTYLE_ON
        if (self->m_state.m_penCap == XPainterPenCapStyle_FlatCap)
            --end;
        else if (self->m_state.m_penCap == XPainterPenCapStyle_SquareCap)
        {
            start -= half;
            end += half;
        }
#endif /* XPAINTER_PENSTYLE_ON */
        crossStart = x1 - half;
        crossEnd = crossStart + width - 1;
#if XPAINTER_PENSTYLE_ON
        if (self->m_state.m_penCap == XPainterPenCapStyle_RoundCap)
        {
            float radius = (float)width * 0.5f;
            int minY = (y1 < y2 ? y1 : y2) - half;
            int maxY = (y1 > y2 ? y1 : y2) + half;
            int minX = x1 - half;
            int maxX = x1 + half;
            for (p = minX; p <= maxX; ++p)
            {
                for (q = minY; q <= maxY; ++q)
                {
                    float py = (float)q + 0.5f;
                    float px = (float)p + 0.5f;
                    float nearest = py;
                    float dy;
                    float dx;
                    float distance;
                    if (nearest < (float)(y1 < y2 ? y1 : y2))
                        nearest = (float)(y1 < y2 ? y1 : y2);
                    if (nearest > (float)(y1 > y2 ? y1 : y2))
                        nearest = (float)(y1 > y2 ? y1 : y2);
                    dy = py - nearest;
                    dx = px - (float)x1;
                    distance = dx * dx + dy * dy;
                    if ((width == 1 && distance <= radius * radius + 1.0e-6f) ||
                        (width > 1 && distance < radius * radius))
                        painterRaster_putPixel(self, p, q, color);
                }
            }
            if (width == 1)
            {
                painterRaster_putPixel(self, x1, y1, color);
                painterRaster_putPixel(self, x2, y2, color);
            }
            return true;
        }
#endif /* XPAINTER_PENSTYLE_ON */
        if (((color >> 24) & 0xffu) == 255u)
        {
            int cl0 = 0;
            int ct0 = 0;
            int cr1 = XImage_width(self->m_image);
            int cb1 = XImage_height(self->m_image);
#if XPAINTER_CLIP_ON
            if (self->m_state.m_hasClip)
            {
                if (self->m_state.m_clipRect.x > cl0)
                    cl0 = self->m_state.m_clipRect.x;
                if (self->m_state.m_clipRect.y > ct0)
                    ct0 = self->m_state.m_clipRect.y;
                if (self->m_state.m_clipRect.x +
                        self->m_state.m_clipRect.width < cr1)
                    cr1 = self->m_state.m_clipRect.x +
                          self->m_state.m_clipRect.width;
                if (self->m_state.m_clipRect.y +
                        self->m_state.m_clipRect.height < cb1)
                    cb1 = self->m_state.m_clipRect.y +
                          self->m_state.m_clipRect.height;
            }
#endif /* XPAINTER_CLIP_ON */
            if (g_surfaceClipActive && self->m_image == g_surfaceClipImage)
            {
                if (g_surfaceClipRect.x > cl0) cl0 = g_surfaceClipRect.x;
                if (g_surfaceClipRect.y > ct0) ct0 = g_surfaceClipRect.y;
                if (g_surfaceClipRect.x + g_surfaceClipRect.width < cr1)
                    cr1 = g_surfaceClipRect.x + g_surfaceClipRect.width;
                if (g_surfaceClipRect.y + g_surfaceClipRect.height < cb1)
                    cb1 = g_surfaceClipRect.y + g_surfaceClipRect.height;
            }
            /* 不透明色按列整段填充（p 为 x、q 为 y）：与水平分支同一
               裁剪盒，轴角色互换。 */
            for (p = crossStart; p <= crossEnd; ++p)
            {
                int s = start;
                int e = end;
                XRect span;
                if (p < cl0 || p >= cr1) continue;
                if (s < ct0) s = ct0;
                if (e >= cb1) e = cb1 - 1;
                if (s > e) continue;
                span.x = p;
                span.y = s;
                span.width = 1;
                span.height = e - s + 1;
                XImage_fillRect(self->m_image, &span, color);
            }
            return true;
        }
        for (p = crossStart; p <= crossEnd; ++p)
            for (q = start; q <= end; ++q)
                painterRaster_putPixel(self, p, q, color);
        return true;
    }
    return false;
}

/**
 * @brief      计算画笔线宽在设备空间的缩放系数（对标 Qt 非 cosmetic 画笔）。
 * @details    对标 Qt：QPen 默认非 cosmetic，线宽随世界变换缩放（cosmetic
 *             画笔才固定为 1 设备像素）。缩放系数取变换作用于两个单位向量
 *             的平均长度：scale=(|M·(1,0)|+|M·(0,1)|)/2
 *             =(sqrt(m11²+m12²)+sqrt(m21²+m22²))/2。
 *             平移/单位变换结果恒为 1.0f，调用方保持原始线宽走原快路径；
 *             退化矩阵（长度为 0 或非有限值）按 cosmetic 口径返回 0，
 *             由调用方回退为 1 设备像素。
 */
static float painterPenWidthScale(const XImageTransform* transform)
{
    float lengthX;
    float lengthY;
    if (!transform) return 0.0f;
    lengthX = sqrtf(transform->m11 * transform->m11 +
                    transform->m12 * transform->m12);
    lengthY = sqrtf(transform->m21 * transform->m21 +
                    transform->m22 * transform->m22);
    if (!isfinite(lengthX) || !isfinite(lengthY))
        return 0.0f;
    return (lengthX + lengthY) * 0.5f;
}

/**
 * @brief      软件光栅画线：变换端点后沿主轴方向偏移绘制粗线。
 */
static bool painterRaster_drawLine(XPainter* self, int x1, int y1,
                                   int x2, int y2)
{
    XImageTransform transform;
    float fx1, fy1, fx2, fy2;
    if (!self || !self->m_image) return false;
    if (!painterEffectiveTransform(&self->m_state, &transform))
        return false;
    /* [2026-11-23 性能] 单位/整数平移直接落设备坐标：省 2 次
       painterMapPoint（除透视外仍两次除法）与 4 次 painterRound
       （floorf+钳位）。整数平移下 round(x+tx)=x+tx 逐位成立。
       判定与 painterMatrixIsIdentity/Translation 之并等价（单次扫描）；
       已算出的有效变换一并传给 drawLineDevice 复用。 */
    {
        float tx = 0.0f;
        float ty = 0.0f;
        if (painterMatrixAxisShift(&transform, &tx, &ty) &&
            tx == (float)(int)tx && ty == (float)(int)ty)
            return painterRaster_drawLineDevice(
                self, x1 + (int)tx, y1 + (int)ty,
                x2 + (int)tx, y2 + (int)ty, &transform);
    }
    if (!painterMapPoint(&transform,
                         (float)x1, (float)y1, &fx1, &fy1) ||
        !painterMapPoint(&transform,
                         (float)x2, (float)y2, &fx2, &fy2))
        return false;
    /* 用户坐标映射到设备空间后取整，再交给设备坐标画线实现；浮点
       入口（QLineF 等价）见 XPainter_drawLine_3，可保留映射前的
       浮点精度。 */
    return painterRaster_drawLineDevice(self, painterRound(fx1),
                                        painterRound(fy1),
                                        painterRound(fx2),
                                        painterRound(fy2), &transform);
}

/**
 * @brief      仅按矩形/区域/表面裁剪同步 scissor（忽略路径裁剪位）。
 * @details    调用方已把路径掩码烘进覆盖图或确认包围盒全满 ⇒ 路径位对
 *             scissor 无意义；临时清位让 ApplyStateClip 继续处理矩形/
 *             区域/表面裁剪。恢复用保存值，不改变外部状态。
 */
static bool painterGpuApplyStateClipRectOnly(XPainter* self)
{
    bool hadPath;
    bool ok;
    if (!self) return false;
    hadPath = self->m_state.m_hasClipPath;
    self->m_state.m_hasClipPath = false;
    ok = painterGpuApplyStateClip(self);
    self->m_state.m_hasClipPath = hadPath;
    return ok;
}

/**
 * @brief      多矩形区域裁剪下的实心 quad：逐区域矩形 scissor 后画同一
 *             quad。
 * @details    区域矩形互不重叠（XRegion 归一化保证）⇒ 每个像素至多命中
 *             一个矩形，混合次数与单次绘制完全相同；与 fillRect 的
 *             「XGPU_FILLRECT_MULTI」多矩形快速路径同款。用于轴对齐粗线
 *             （网格线/边框）在 region 裁剪下的 GPU 直绘，取代整段画布
 *             重入（实测图表页 ~1000 段/秒的画布 flush 主源）。
 *             带表面裁剪时逐矩形求交；路径裁剪/单矩形/无裁剪返回 false
 *             （单矩形与无裁剪本应已被 ApplyStateClip 接受，调用方走
 *             原兜底路径）。
 */
static bool painterGpuDrawSolidQuadRegion(XPainter* self, float q1x,
                                          float q1y, float q2x, float q2y,
                                          float q3x, float q3y, float q4x,
                                          float q4y, uint32_t premul,
                                          bool sourceOver)
{
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
    int recti;
    if (!self || !self->m_gpuBackend) return false;
    if (painterClipPathActive(self)) return false;
    if (!self->m_state.m_hasClip) return false;
    if (self->m_state.m_clipRegion.count <= 0) return true;
    if (self->m_state.m_clipRegion.count == 1) return false;
    /* 即将出 GPU 原语：待定画布批先落盘。 */
    painterGpuBatchFlush();
    for (recti = 0; recti < self->m_state.m_clipRegion.count; ++recti)
    {
        XRect clip = self->m_state.m_clipRegion.rects[recti];
        if (g_surfaceClipActive && self->m_image == g_surfaceClipImage)
            clip = XRect_intersected(&clip, &g_surfaceClipRect);
        XGpuRenderBackend_setClipRect(self->m_gpuBackend, &clip);
        if (!XGpuRenderBackend_drawSolidQuad(self->m_gpuBackend, q1x, q1y,
                                             q2x, q2y, q3x, q3y, q4x, q4y,
                                             premul, sourceOver))
            return false;
    }
    return true;
#else
    (void)self; (void)q1x; (void)q1y; (void)q2x; (void)q2y;
    (void)q3x; (void)q3y; (void)q4x; (void)q4y; (void)premul;
    (void)sourceOver;
    return false;
#endif
}

/**
 * @brief      路径裁剪掩码在设备矩形内是否全满覆盖。
 * @details    实心 quad/粗线这类无法逐像素烘焙掩码的原语：包围盒内掩码
 *             全 255 时可安全用矩形 scissor + 原语直绘（裁剪在盒内恒等）。
 *             越出掩码范围按「非全满」处理（保守回退画布）。掩码来自
 *             会话级惰性缓存，查询 O(w*h)，对象是细长线段包围盒，成本
 *             远低于一次画布 flush+上传。
 */
static bool painterClipMaskFullyOpaque(XPainter* self, int x0, int y0,
                                       int x1, int y1)
{
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
    int y;
    if (!self) return false;
    if (!painterClipMaskEnsure(self)) return false;
    if (!self->m_clipMaskData || self->m_clipMaskWidth <= 0 ||
        self->m_clipMaskHeight <= 0)
        return false;
    if (x0 < self->m_clipMaskLeft || y0 < self->m_clipMaskTop ||
        x1 >= self->m_clipMaskLeft + self->m_clipMaskWidth ||
        y1 >= self->m_clipMaskTop + self->m_clipMaskHeight)
        return false;
    for (y = y0; y <= y1; ++y)
    {
        const uint8_t* row = self->m_clipMaskData +
            (size_t)(y - self->m_clipMaskTop) *
            (size_t)self->m_clipMaskWidth;
        int x;
        for (x = x0; x <= x1; ++x)
            if (row[x - self->m_clipMaskLeft] != 255u) return false;
    }
    return true;
#else
    (void)self; (void)x0; (void)y0; (void)x1; (void)y1;
    return true;
#endif
}

/**
 * @brief      设备坐标画线（端点已映射并取整到设备像素网格）。
 * @details    从 painterRaster_drawLine 拆出的公共尾部：包围盒裁剪、
 *             笔宽随变换缩放、GPU 轴对齐快速路径与软件 Bresenham。
 *             供整数入口（映射+取整后）与浮点入口（drawLine_3，保留
 *             浮点精度映射）共用，保证两条入口逐像素一致。
 */
static bool painterRaster_drawLineDevice(XPainter* self, int ix1, int iy1,
                                         int ix2, int iy2,
                                         const XImageTransform* known)
{
    XImageTransform transform;
    int dx, dy;
    int64_t adx, ady;
    int width, start, end, k;
    uint32_t color;
    if (!self || !self->m_image) return false;
    /* [2026-11-23 性能] 调用方（painterRaster_drawLine / 浮点入口）已算过
       有效变换时直接复用，省一次 19 字段缓存比较；回放回调等无缓存
       现场仍在本函数内计算。 */
    if (known)
        transform = *known;
    else if (!painterEffectiveTransform(&self->m_state, &transform))
        return false;
    /* 线段包围盒（含笔宽半径外扩）完全在有效裁剪外：零像素可见，
       跳过整段 Bresenham 走查（网格线/边框/序列线高频场景）。 */
    {
        int cl0 = 0;
        int ct0 = 0;
        int cr1 = XImage_width(self->m_image);
        int cb1 = XImage_height(self->m_image);
        int half;
        int minx;
        int maxx;
        int miny;
        int maxy;
        width = self->m_state.m_penWidth;
        /* 非 cosmetic 画笔：线宽按有效变换的实际缩放系数放大（对标
           QPainter：pen 不是 cosmetic 时笔宽随世界变换缩放）。平移/
           单位变换系数恒为 1.0f，保持原始线宽与既有快路径零回归；
           系数为 0（退化矩阵）或笔宽为 0 时按 cosmetic 处理，保持
           1 设备像素。 */
        if (width >= 1 &&
            !(transform.m11 == 1.0f && transform.m22 == 1.0f &&
              transform.m12 == 0.0f && transform.m21 == 0.0f))
        {
            /* [2026-11-23 性能] 单位缩放（恒等/纯平移，最常见）跳过
               painterPenWidthScale 的两次 sqrtf；此时其返回值恒为 1，
               行为逐位不变。 */
            float widthScale = painterPenWidthScale(&transform);
            if (widthScale <= 0.0f)
                width = 1;
            else if (widthScale != 1.0f)
            {
                int scaled = painterRound((float)width * widthScale);
                width = scaled >= 1 ? scaled : 1;
            }
        }
        if (width < 1) width = 1;
        half = width / 2 + 1;
        minx = (ix1 < ix2 ? ix1 : ix2) - half;
        maxx = (ix1 > ix2 ? ix1 : ix2) + half;
        miny = (iy1 < iy2 ? iy1 : iy2) - half;
        maxy = (iy1 > iy2 ? iy1 : iy2) + half;
#if XPAINTER_CLIP_ON
        if (self->m_state.m_hasClip)
        {
            if (self->m_state.m_clipRect.x > cl0)
                cl0 = self->m_state.m_clipRect.x;
            if (self->m_state.m_clipRect.y > ct0)
                ct0 = self->m_state.m_clipRect.y;
            if (self->m_state.m_clipRect.x + self->m_state.m_clipRect.width < cr1)
                cr1 = self->m_state.m_clipRect.x + self->m_state.m_clipRect.width;
            if (self->m_state.m_clipRect.y + self->m_state.m_clipRect.height < cb1)
                cb1 = self->m_state.m_clipRect.y + self->m_state.m_clipRect.height;
        }
        if (g_surfaceClipActive && self->m_image == g_surfaceClipImage)
        {
            if (g_surfaceClipRect.x > cl0)
                cl0 = g_surfaceClipRect.x;
            if (g_surfaceClipRect.y > ct0)
                ct0 = g_surfaceClipRect.y;
            if (g_surfaceClipRect.x + g_surfaceClipRect.width < cr1)
                cr1 = g_surfaceClipRect.x + g_surfaceClipRect.width;
            if (g_surfaceClipRect.y + g_surfaceClipRect.height < cb1)
                cb1 = g_surfaceClipRect.y + g_surfaceClipRect.height;
        }
#endif /* XPAINTER_CLIP_ON */
        if (maxx < cl0 || minx >= cr1 || maxy < ct0 || miny >= cb1)
            return true;
    }
    color = painterApplyOpacity(self->m_state.m_penColor, self->m_state.m_opacity);
    dx = ix2 - ix1;
    dy = iy2 - iy1;
#if XPAINTER_PATH_ON && XPAINTER_RENDERHINT_ON
    /* 对标 Qt raster 引擎（qt_rasterize → QRasterPaintEngine::drawLines
       的 AA 管线）：Antialiasing 提示开启时线段走浮点覆盖率光栅化。
       性能门控约定（本批次时间盒）：
       - 仅斜线（dx!=0 且 dy!=0）进入 AA 分支；水平/垂直整数线保持
         既有硬边路径逐像素一致（轴向零回归：轴线像素覆盖本已饱和，
         开 AA 只有开销没有视觉收益）；
       - 零长度线（drawPoint 落地形态）与 GPU 轴对齐快速路径不受影响；
       - 虚线在用户域拆段（painterDrawLineStyled）后逐段进入本分支，
         间隙像素不被触碰，仍是背景；
       - hint 关闭时不进入本分支，Bresenham 路径逐字节零回归。 */
    if ((self->m_state.m_renderHints & XPainterRenderHint_Antialiasing) != 0u &&
        dx != 0 && dy != 0)
    {
        if (xpainter_quad_prof_on()) g_xpainterQuadProf.m_diagAa += 1;
        return painterRaster_drawLineAntialiased(self, (float)ix1, (float)iy1,
                                                 (float)ix2, (float)iy2,
                                                 width);
    }
#endif /* XPAINTER_PATH_ON && XPAINTER_RENDERHINT_ON */
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    /* 画线 GPU 快速路径：Solid 笔 + 非 RoundCap + 轴对齐（水平/垂直）
       线段以半开像素范围 quad 提交——与软件 drawAxisLine 的像素范围
       逐像素一致（覆盖控件边框这一最高频场景）。斜线、虚线、圆头与
       零尺寸点保持整帧降级（光栅差异/复杂栅格，正确性优先）。 */
    if (self->m_gpuActive)
    {
        bool solidLine = true;
        bool roundCap = false;
        int half = width / 2;
        int a0;
        int a1;
        int c0;
#if XPAINTER_PENSTYLE_ON
        solidLine = self->m_state.m_penStyle == XPainterPenStyle_SolidLine;
        roundCap = self->m_state.m_penCap == XPainterPenCapStyle_RoundCap;
#endif /* XPAINTER_PENSTYLE_ON */
        if (solidLine && width >= 1 && dx == 0 && dy == 0 &&
            !(roundCap && width > 1))
        {
            /* [M4c 2026-11-22] 零长度点（图表数据点/散点）：Qt 对
               Flat/SquareCap 的点用宽度方块，像素范围 = [x-half,
               x-half+width) × 同 y，与软件逐像素一致 ⇒ 直接 quad。
               RoundCap(width>1) 是圆，保持画布软件路径。
               实测图表页 2076 次/5s 的画布重入**全部**是此类点
               （lCa=lCd=0、lCt=2076）。 */
            uint32_t premul;
            unsigned pa = (color >> 24) & 0xffu;
            int s = -(width / 2);
            float q1x = (float)(ix1 + s);
            float q1y = (float)(iy1 + s);
            float q2x = (float)(ix1 + s + width);
            float q2y = q1y;
            float q3x = q1x;
            float q3y = (float)(iy1 + s + width);
            float q4x = q2x;
            float q4y = q3y;
            premul = (pa == 255u) ? color :
                     ((uint32_t)pa << 24) |
                     ((uint32_t)(((((color >> 16) & 0xffu) * pa) + 127) / 255) << 16) |
                     ((uint32_t)(((((color >> 8) & 0xffu) * pa) + 127) / 255) << 8) |
                     (uint32_t)(((((color & 0xffu)) * pa) + 127) / 255);
            if (painterClipPathActive(self))
            {
                if (!painterClipMaskFullyOpaque(self, ix1 + s, iy1 + s,
                                                ix1 + s + width - 1,
                                                iy1 + s + width - 1))
                    goto drawLineCanvas;
                painterGpuBatchFlush();
                if (!painterGpuApplyStateClipRectOnly(self))
                    goto drawLineCanvas;
            }
            else
            {
                painterGpuBatchFlush();
                if (!painterGpuApplyStateClip(self))
                {
                    if (!painterGpuDrawSolidQuadRegion(
                            self, q1x, q1y, q2x, q2y, q3x, q3y, q4x, q4y,
                            premul,
                            self->m_state.m_compositionMode ==
                                XPainterCompositionMode_SourceOver))
                        goto drawLineCanvas;
                    return true;
                }
            }
            {
                bool quadOk = XGpuRenderBackend_drawSolidQuad(
                    self->m_gpuBackend, q1x, q1y, q2x, q2y, q3x, q3y, q4x,
                    q4y, premul,
                    self->m_state.m_compositionMode ==
                        XPainterCompositionMode_SourceOver);
                if (!quadOk && !painterGpuSyncRequested())
                    goto drawLineCanvas;
                return quadOk;
            }
        }
        else if (solidLine && !roundCap && width >= 1 &&
                 ((dx == 0) != (dy == 0)))
        {
            uint32_t premul;
            unsigned a = (color >> 24) & 0xffu;
            float q1x, q1y, q2x, q2y, q3x, q3y, q4x, q4y;
            if (dy == 0)
            {
                a0 = ix1 < ix2 ? ix1 : ix2;
                a1 = ix1 > ix2 ? ix1 : ix2;
                c0 = iy1 - half;
#if XPAINTER_PENSTYLE_ON
                if (self->m_state.m_penCap ==
                    XPainterPenCapStyle_FlatCap)
                    --a1;
                else if (self->m_state.m_penCap ==
                         XPainterPenCapStyle_SquareCap)
                {
                    a0 -= half;
                    a1 += half;
                }
#endif /* XPAINTER_PENSTYLE_ON */
                q1x = (float)a0;             q1y = (float)c0;
                q2x = (float)(a1 + 1);       q2y = (float)c0;
                q3x = (float)a0;             q3y = (float)(c0 + width);
                q4x = (float)(a1 + 1);       q4y = (float)(c0 + width);
            }
            else
            {
                a0 = iy1 < iy2 ? iy1 : iy2;
                a1 = iy1 > iy2 ? iy1 : iy2;
                c0 = ix1 - half;
#if XPAINTER_PENSTYLE_ON
                if (self->m_state.m_penCap ==
                    XPainterPenCapStyle_FlatCap)
                    --a1;
                else if (self->m_state.m_penCap ==
                         XPainterPenCapStyle_SquareCap)
                {
                    a0 -= half;
                    a1 += half;
                }
#endif /* XPAINTER_PENSTYLE_ON */
                q1x = (float)c0;             q1y = (float)a0;
                q2x = (float)c0;             q2y = (float)(a1 + 1);
                q3x = (float)(c0 + width);   q3y = (float)a0;
                q4x = (float)(c0 + width);   q4y = (float)(a1 + 1);
            }
            /* [2026-11-23] 不透明笔色无需预乘（v*255+127)/255 == v）：
               省 3 次整数除法（线/点每帧数千次）。 */
            premul = (a == 255u) ? color :
                     ((uint32_t)a << 24) |
                     ((uint32_t)(((((color >> 16) & 0xffu) * a) + 127) / 255) << 16) |
                     ((uint32_t)(((((color >> 8) & 0xffu) * a) + 127) / 255) << 8) |
                     (uint32_t)(((((color & 0xffu)) * a) + 127) / 255);
            /* 注意：掩码判定是纯 CPU，放在冲批之前——若最终落回画布，
               与相邻线段合并成同一画布批（逐段冲批是 ~1000 次/秒
               flush 的主源）。确定要出 GPU 原语时按「先冲批、后设
               scissor」的顺序：冲批的局部上传递交会改 scissor，顺序
               反了会把本 quad 裁进上一笔脏区。 */
            if (painterClipPathActive(self))
            {
                /* [M4b] 路径裁剪：包围盒内掩码全满时可安全直绘（盒内
                   裁剪恒等），否则回退画布（软件 Bresenham+掩码）。 */
                float mnx = q1x, mxx = q1x, mny = q1y, mxy = q1y;
                if (q2x < mnx) mnx = q2x;
                if (q2x > mxx) mxx = q2x;
                if (q2y < mny) mny = q2y;
                if (q2y > mxy) mxy = q2y;
                if (q3x < mnx) mnx = q3x;
                if (q3x > mxx) mxx = q3x;
                if (q3y < mny) mny = q3y;
                if (q3y > mxy) mxy = q3y;
                if (q4x < mnx) mnx = q4x;
                if (q4x > mxx) mxx = q4x;
                if (q4y < mny) mny = q4y;
                if (q4y > mxy) mxy = q4y;
                if (xpainter_prof_requested())
                    ++g_xpainterProf.m_lineClipPath;
                if (!painterClipMaskFullyOpaque(
                        self, (int)floorf(mnx), (int)floorf(mny),
                        (int)ceilf(mxx), (int)ceilf(mxy)))
                    goto drawLineCanvas;
                painterGpuBatchFlush();
                if (!painterGpuApplyStateClipRectOnly(self))
                    goto drawLineCanvas;
                if (xpainter_prof_requested())
                    ++g_xpainterProf.m_lineMaskPass;
            }
            else
            {
                painterGpuBatchFlush();
                if (!painterGpuApplyStateClip(self))
                {
                    /* [M4b] 多矩形区域裁剪：逐矩形 scissor 直绘同一
                       quad（区域互不重叠 ⇒ 混合次数不变），不再整段
                       落画布。 */
                    if (!painterGpuDrawSolidQuadRegion(
                            self, q1x, q1y, q2x, q2y, q3x, q3y, q4x, q4y,
                            premul,
                            self->m_state.m_compositionMode ==
                                XPainterCompositionMode_SourceOver))
                        goto drawLineCanvas;
                    return true;
                }
            }
            {
                bool quadOk = XGpuRenderBackend_drawSolidQuad(
                    self->m_gpuBackend, q1x, q1y, q2x, q2y, q3x, q3y, q4x,
                    q4y, premul,
                    self->m_state.m_compositionMode ==
                        XPainterCompositionMode_SourceOver);
                if (xpainter_quad_prof_on())
                {
                    g_xpainterQuadProf.m_axisQuad += 1;
                    if (!quadOk) g_xpainterQuadProf.m_axisQuadFalse += 1;
                }
                /* 提交失败（顶点容量不足等）：回退画布重入而非丢段
                   （此前 return false 直接丢段——容量临界帧尾段静默
                   消失）。SYNC 契约下 fastpath 本就不该走，直退。 */
                if (!quadOk && !painterGpuSyncRequested())
                    goto drawLineCanvas;
                return quadOk;
            }
        }
        /* 斜线 quad 快速路径（XGPU_FASTPATH_EXT 扩展路由，默认关——env
           未设时 painterGpuFastPathExtRequested 恒 false，需显式 "1"）：
           非轴对齐 SolidLine 硬边线段此前逐段落入下方批量画布回退
           （椭圆描边=32 段折线、箭头/对角连线皆此族），且与相邻原语
           交错时每命令触发一次暂存画布冲批上传——REGION_DISABLE 口径
           实测 page0 ~85 次/帧、page5 ~59 次/帧提交（2026-09-25）。
           以线段法向偏移四边形（与 AA 光栅 painterRaster_drawLine-
           Antialiased 同构：法向各偏移半线宽；端帽对标 Qt SquareCap
           默认沿方向延伸半线宽补端点像素，FlatCap 不延伸）经
           drawSolidQuad 提交，XGPU_PROF 统计口径与轴向快速路径一致
           （solidQuad 计数）。GL 四边形光栅与 Bresenham 覆盖非逐位
           一致（视觉等价，同半透明 fillRect 快速路径口径），故
           XGUI_GPU_SYNC=1 像素契约保持画布路径；XGPU_FASTPATH_EXT=0
           整体回退。多矩形 region 裁剪不校验（沿用轴向快速路径语义）。 */
        else if (solidLine && !roundCap && width >= 1 &&
                 dx != 0 && dy != 0 &&
                 painterGpuFastPathExtRequested() &&
                 !painterGpuSyncRequested()
                 )
        {
            uint32_t premul;
            unsigned a = (color >> 24) & 0xffu;
            float q1x, q1y, q2x, q2y, q3x, q3y, q4x, q4y;
            float ax = (float)ix1;
            float ay = (float)iy1;
            float bx = (float)ix2;
            float by = (float)iy2;
            float len = (float)sqrt((double)dx * (double)dx +
                                    (double)dy * (double)dy);
            float hw = (float)width * 0.5f;
            float nx = (float)-dy / len; /* 单位法向：垂直于线段方向。 */
            float ny = (float)dx / len;
            float extend = hw;
            float ex;
            float ey;
#if XPAINTER_PENSTYLE_ON
            if (self->m_state.m_penCap == XPainterPenCapStyle_FlatCap)
                extend = 0.0f;
#endif /* XPAINTER_PENSTYLE_ON */
            ex = (float)dx / len * extend;
            ey = (float)dy / len * extend;
            /* [2026-11-23] 不透明笔色无需预乘（v*255+127)/255 == v）：
               省 3 次整数除法（线/点每帧数千次）。 */
            premul = (a == 255u) ? color :
                     ((uint32_t)a << 24) |
                     ((uint32_t)(((((color >> 16) & 0xffu) * a) + 127) / 255) << 16) |
                     ((uint32_t)(((((color >> 8) & 0xffu) * a) + 127) / 255) << 8) |
                     (uint32_t)(((((color & 0xffu)) * a) + 127) / 255);
            /* 角序与轴向分支一致（a 端法向负侧/b 端法向负侧/a 端正侧/
               b 端正侧，即「上边一对+下边一对」三角剖分约定）。先算
               quad：路径裁剪的包围盒掩码判定需要它。 */
            q1x = ax - nx * hw - ex;  q1y = ay - ny * hw - ey;
            q2x = bx - nx * hw + ex;  q2y = by - ny * hw + ey;
            q3x = ax + nx * hw - ex;  q3y = ay + ny * hw - ey;
            q4x = bx + nx * hw + ex;  q4y = by + ny * hw + ey;
            /* 判定落回画布时不冲批（与相邻线段合并成一批）；确定出 GPU
               原语时先冲批再设 scissor（冲批的局部上传递交会改 scissor）。 */
            if (painterClipPathActive(self))
            {
                /* [M4b] 路径裁剪：包围盒内掩码全满 ⇒ 直绘；否则画布。 */
                float mnx = q1x, mxx = q1x, mny = q1y, mxy = q1y;
                if (q2x < mnx) mnx = q2x;
                if (q2x > mxx) mxx = q2x;
                if (q2y < mny) mny = q2y;
                if (q2y > mxy) mxy = q2y;
                if (q3x < mnx) mnx = q3x;
                if (q3x > mxx) mxx = q3x;
                if (q3y < mny) mny = q3y;
                if (q3y > mxy) mxy = q3y;
                if (q4x < mnx) mnx = q4x;
                if (q4x > mxx) mxx = q4x;
                if (q4y < mny) mny = q4y;
                if (q4y > mxy) mxy = q4y;
                if (xpainter_prof_requested())
                    ++g_xpainterProf.m_lineClipPath;
                if (!painterClipMaskFullyOpaque(
                        self, (int)floorf(mnx), (int)floorf(mny),
                        (int)ceilf(mxx), (int)ceilf(mxy)))
                    goto drawLineCanvas;
                painterGpuBatchFlush();
                if (!painterGpuApplyStateClipRectOnly(self))
                    goto drawLineCanvas;
                if (xpainter_prof_requested())
                    ++g_xpainterProf.m_lineMaskPass;
            }
            else
            {
                painterGpuBatchFlush();
                if (!painterGpuApplyStateClip(self))
                {
                    /* [M4b] 多矩形区域裁剪：逐矩形 scissor 直绘同一
                       quad（区域互不重叠 ⇒ 混合次数不变），不再整段
                       落画布。 */
                    if (!painterGpuDrawSolidQuadRegion(
                            self, q1x, q1y, q2x, q2y, q3x, q3y, q4x, q4y,
                            premul,
                            self->m_state.m_compositionMode ==
                                XPainterCompositionMode_SourceOver))
                        goto drawLineCanvas;
                    return true;
                }
            }
            {
                bool quadOk = XGpuRenderBackend_drawSolidQuad(
                    self->m_gpuBackend, q1x, q1y, q2x, q2y, q3x, q3y, q4x,
                    q4y, premul,
                    self->m_state.m_compositionMode ==
                        XPainterCompositionMode_SourceOver);
                if (xpainter_quad_prof_on())
                {
                    g_xpainterQuadProf.m_diagExt += 1;
                    if (!quadOk) g_xpainterQuadProf.m_diagExtFalse += 1;
                }
                /* 提交失败（顶点容量不足等）：回退画布重入而非丢段
                   （同轴向分支注释）。SYNC 契约下本分支不进入，直退。 */
                if (!quadOk && !painterGpuSyncRequested())
                    goto drawLineCanvas;
                return quadOk;
            }
        }
        /* 虚线非轴向段/圆头/零尺寸点/SYNC 契约/扩展开关关闭/状态裁剪
           不支持：软件光栅局部提交（不整帧降级）。端点已是设备坐标，
           重入 painterRaster_drawLineDevice 不再映射。 */
        drawLineCanvas:
        {
            PainterGpuLineArgs args = { ix1, iy1, ix2, iy2 };
            /* 线回退归因探针（XGPU_LINE_TRACE=1，前 60 条）：定位「稳态
               仍有画布重入」时到底是虚线/圆头/裁剪区域/路径掩码哪一类。 */
            {
                static int ltOn = -1;
                static int ltCount = 0;
                if (ltOn < 0)
                    ltOn = XSystem_environment("XGPU_LINE_TRACE") ? 1 : 0;
                if (ltOn && ltCount < 60)
                {
                    ++ltCount;
                    XPrintf("[line-trace] style=%d cap=%d w=%d dx=%d dy=%d "
                            "clip=%d crect=%d,%d %dx%d region=%d "
                            "rrect=%d,%d %dx%d path=%d aa=%d sync=%d "
                            "img=%dx%d win=%d\n",
                            (int)self->m_state.m_penStyle,
                            (int)self->m_state.m_penCap, width, dx, dy,
                            self->m_state.m_hasClip ? 1 : 0,
                            self->m_state.m_clipRect.x,
                            self->m_state.m_clipRect.y,
                            self->m_state.m_clipRect.width,
                            self->m_state.m_clipRect.height,
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
                            self->m_state.m_clipRegion.count,
#else
                            0,
#endif
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
                            self->m_state.m_clipRegion.count > 0
                                ? self->m_state.m_clipRegion.rects[0].x : -1,
                            self->m_state.m_clipRegion.count > 0
                                ? self->m_state.m_clipRegion.rects[0].y : -1,
                            self->m_state.m_clipRegion.count > 0
                                ? self->m_state.m_clipRegion.rects[0].width : -1,
                            self->m_state.m_clipRegion.count > 0
                                ? self->m_state.m_clipRegion.rects[0].height : -1,
#else
                            -1, -1, -1, -1,
#endif
                            self->m_state.m_hasClipPath ? 1 : 0,
                            (self->m_state.m_renderHints &
                             XPainterRenderHint_Antialiasing) ? 1 : 0,
                            painterGpuSyncRequested() ? 1 : 0,
                            XImage_width(self->m_image),
                            XImage_height(self->m_image),
                            (self->m_gpuBackend &&
                             XGpuRenderBackend_isWindowMode(
                                 self->m_gpuBackend)) ? 1 : 0);
                }
            }
            if (xpainter_quad_prof_on() && dx != 0 && dy != 0)
                g_xpainterQuadProf.m_diagCanvas += 1;
            if (xpainter_prof_requested())
            {
                if (dx == 0 && dy == 0)
                    ++g_xpainterProf.m_lineCanvasPoint;
                else if (dx != 0 && dy != 0)
                    ++g_xpainterProf.m_lineCanvasDiag;
                else
                    ++g_xpainterProf.m_lineCanvasAxial;
            }
            XRect lineRect;
            int lx0 = (ix1 < ix2 ? ix1 : ix2) - (int)width / 2 - 2;
            int ly0 = (iy1 < iy2 ? iy1 : iy2) - (int)width / 2 - 2;
            int lx1 = (ix1 > ix2 ? ix1 : ix2) + (int)width / 2 + 2;
            int ly1 = (iy1 > iy2 ? iy1 : iy2) + (int)width / 2 + 2;
            lineRect.x = lx0;
            lineRect.y = ly0;
            lineRect.width = lx1 - lx0 + 1;
            lineRect.height = ly1 - ly0 + 1;
            return painterGpuSubmitSoftwareCommandRect(
                self, painterGpuDrawLineDeviceCommand, &args, &lineRect);
        }
    }
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
    start = -(width / 2);
    end = start + width;
    if (dx == 0 && dy == 0)
    {
        /* Qt 对 drawPoint 的 Flat/SquareCap 使用宽度方块，RoundCap
           使用圆形覆盖；宽度为 1 时三种样式都至少覆盖中心像素。 */
#if XPAINTER_PENSTYLE_ON
        if (self->m_state.m_penCap == XPainterPenCapStyle_RoundCap && width > 1)
        {
            float radius = (float)width * 0.5f;
            int j;
            int min = -(width / 2) - 1;
            int max = (width / 2) + 1;
            for (k = min; k <= max; ++k)
            {
                for (j = min; j <= max; ++j)
                {
                    float dxp = (float)j + 0.5f;
                    float dyp = (float)k + 0.5f;
                    if (dxp * dxp + dyp * dyp < radius * radius)
                        painterRaster_putPixel(self, ix1 + j, iy1 + k, color);
                }
            }
        }
        else
#endif /* XPAINTER_PENSTYLE_ON */
        {
            for (k = start; k < end; ++k)
            {
                int j;
                for (j = start; j < end; ++j)
                    painterRaster_putPixel(self, ix1 + j, iy1 + k, color);
            }
        }
        return true;
    }
    if (painterRaster_drawAxisLine(self, ix1, iy1, ix2, iy2, width, color))
        return true;
    adx = dx >= 0 ? (int64_t)dx : -(int64_t)dx;
    ady = dy >= 0 ? (int64_t)dy : -(int64_t)dy;
    if (adx >= ady)
    {
        /* 主方向为 X：沿 Y 轴方向平行偏移形成粗线 */
        for (k = start; k < end; ++k)
            painterRaster_bresenham(self, ix1, iy1 + k, ix2, iy2 + k, color);
    }
    else
    {
        /* 主方向为 Y：沿 X 轴方向平行偏移形成粗线 */
        for (k = start; k < end; ++k)
            painterRaster_bresenham(self, ix1 + k, iy1, ix2 + k, iy2, color);
    }
    return true;
}

/* ========== 画刷标准图案（Qt 8x8 位表，MonoLSB） ========== */

/* Qt 6.8 qt_patternForBrush() 的 8x8 位图案（qbrush.cpp）：每行一个
   字节，bit(x&7) 置位=画刷色。索引 = XPainterBrushStyle - Dense1Pattern。 */
static const uint8_t kBrushPatterns[13][8] = {
    { 0x00, 0x44, 0x00, 0x00, 0x00, 0x44, 0x00, 0x00 }, /* dense1 */
    { 0x88, 0x00, 0x22, 0x00, 0x88, 0x00, 0x22, 0x00 }, /* dense2 */
    { 0xaa, 0x44, 0xaa, 0x11, 0xaa, 0x44, 0xaa, 0x11 }, /* dense3 */
    { 0x55, 0xaa, 0x55, 0xaa, 0x55, 0xaa, 0x55, 0xaa }, /* dense4 */
    { 0x55, 0xbb, 0x55, 0xee, 0x55, 0xbb, 0x55, 0xee }, /* dense5 */
    { 0x77, 0xff, 0xdd, 0xff, 0x77, 0xff, 0xdd, 0xff }, /* dense6 */
    { 0xff, 0xbb, 0xff, 0xff, 0xff, 0xbb, 0xff, 0xff }, /* dense7 */
    { 0xff, 0xff, 0xff, 0x00, 0xff, 0xff, 0xff, 0xff }, /* hor */
    { 0xef, 0xef, 0xef, 0xef, 0xef, 0xef, 0xef, 0xef }, /* ver */
    { 0xef, 0xef, 0xef, 0x00, 0xef, 0xef, 0xef, 0xef }, /* cross */
    { 0x7f, 0xbf, 0xdf, 0xef, 0xf7, 0xfb, 0xfd, 0xfe }, /* bdiag */
    { 0xfe, 0xfd, 0xfb, 0xf7, 0xef, 0xdf, 0xbf, 0x7f }, /* fdiag */
    { 0x7e, 0xbd, 0xdb, 0xe7, 0xe7, 0xdb, 0xbd, 0x7e }, /* dcross */
};

/** @brief 当前画刷是否为标准图案样式（Dense1..DiagCross）。 */
static bool painterPatternActive(const XPainter* self)
{
#if XPAINTER_BRUSH_ON
    int s;
    if (!self) return false;
    s = (int)self->m_state.m_brush.m_style;
    return s >= (int)XPainterBrushStyle_Dense1Pattern &&
           s <= (int)XPainterBrushStyle_DiagCrossPattern;
#else
    (void)self;
    return false;
#endif /* XPAINTER_BRUSH_ON */
}

/** @brief 设备坐标 (x,y) 处图案位；非图案画刷恒返回 true（全画）。 */
static bool painterPatternBit(const XPainter* self, int x, int y)
{
#if XPAINTER_BRUSH_ON
    int s;
    if (!self) return true;
    s = (int)self->m_state.m_brush.m_style;
    if (s < (int)XPainterBrushStyle_Dense1Pattern ||
        s > (int)XPainterBrushStyle_DiagCrossPattern)
        return true;
    return (kBrushPatterns[s - (int)XPainterBrushStyle_Dense1Pattern]
                [y & 7] >> (x & 7)) & 1u;
#else
    (void)self; (void)x; (void)y;
    return true;
#endif /* XPAINTER_BRUSH_ON */
}

/**
 * @brief      软件光栅填充矩形。
 * @note       恒等变换且不透明/源替换时可走 XImage_fillRect 快速路径；
 *             否则按变换后包围盒逐像素反算用户坐标并做像素中心采样。
 */
static bool painterRaster_fillRect(XPainter* self, const XRect* rect,
                                   uint32_t color)
{
    XPainterState* state;
    XImageTransform transform;
    XImageTransform inverse;
    uint32_t effective;
    float minX, minY, maxX, maxY;
    int px0, py0, px1, py1;
    if (!self || !self->m_image || !rect) return false;
    state = &self->m_state;
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    /* GPU 快速路径：单位变换 + 矩形裁剪（或无裁剪）+ Source/SourceOver。 */
    if (self->m_gpuActive)
    {
        bool clipOk = true;
        bool compOk;
        float tx = 0.0f;
        float ty = 0.0f;
        XRect deviceRect;
        if (!painterEffectiveTransform(state, &transform))
            return false;
        if (!painterMatrixAxisShift(&transform, &tx, &ty))
        {
            /* 旋转/缩放（含 DPR≠1 折入有效变换的等比缩放）等复杂变换：
               GPU 原语暂不支持，降级软件——painterGpuFallback 已把本
               painter 降为纯软件（m_gpuActive=false，FBO 已并入 m_image），
               本命令由下方 GPU 块外的纯软件路径补画（drawText/drawGlyph
               「降级后软件补画」同款）。 */
            painterGpuFallback(self);
        }
        else
        {
            deviceRect = *rect;
            if (tx != 0.0f || ty != 0.0f)
            {
                deviceRect.x += (int)tx;
                deviceRect.y += (int)ty;
            }
#if XPAINTER_CLIP_ON
            if (state->m_hasClip)
            {
#if XPAINTER_CLIP_REGION_ON
                /* 单矩形 region 可用 scissor；多矩形区域 → 软件。 */
                if (!XRegion_isEmpty(&state->m_clipRegion) &&
                    state->m_clipRegion.count > 1)
                    clipOk = false;
                else
#endif /* XPAINTER_CLIP_REGION_ON */
                if (state->m_clipRect.width <= 0 ||
                    state->m_clipRect.height <= 0)
                    clipOk = false;
#if XPAINTER_PATH_ON
                /* 路径裁剪非矩形快路径：GPU scissor 无法表达 → 软件局部
                   提交（沿用既有 GPU 局部提交模式）。 */
                if (state->m_hasClipPath)
                    clipOk = false;
#endif /* XPAINTER_PATH_ON */
            }
#endif /* XPAINTER_CLIP_ON */
            compOk =
                state->m_compositionMode == XPainterCompositionMode_Source ||
                state->m_compositionMode == XPainterCompositionMode_SourceOver;
            /* 半透明色经 GL 预乘管线的舍入序列与 XImage 非预乘整数
               合成有 ±1 LSB 差异：SYNC 回归口径（每命令读回比对精确
               整值）保持局部提交；实渲染（非 SYNC）走 GL 预乘混合
               原语（xgld_fill_rect 内部预乘 + 标准 source-over，
               视觉正确）——图表面积序列等大面积半透明填充不再
               退化为逐命令上传+读回的局部提交（--gpu 图表页卡顿
               的主因，1900 次/帧 local-submit 实测）。 */
            if (compOk && ((color >> 24) != 0xffu) &&
                painterGpuSyncRequested())
                compOk = false;
            /* 标准图案画刷无 GPU 原语：强制软件局部提交。 */
            if (painterPatternActive(self))
                compOk = false;
            if (clipOk && compOk)
            {
                painterGpuBatchFlush(); /* 批量：待定批先回 FBO，再设裁剪。 */
#if XPAINTER_CLIP_ON
                {
                    /* 裁剪矩形：单矩形 region 优先（精确），否则包围矩形。 */
                    XRect clipDevice = state->m_clipRect;
#if XPAINTER_CLIP_REGION_ON
                    if (state->m_hasClip &&
                        state->m_clipRegion.count == 1)
                        clipDevice = state->m_clipRegion.rects[0];
#endif /* XPAINTER_CLIP_REGION_ON */
                    XGpuRenderBackend_setClipRect(
                        self->m_gpuBackend,
                        state->m_hasClip ? &clipDevice : NULL);
                }
#else
                XGpuRenderBackend_setClipRect(self->m_gpuBackend, NULL);
#endif /* XPAINTER_CLIP_ON */
                XGpuRenderBackend_fillRect(
                    self->m_gpuBackend, &deviceRect, color, state->m_opacity,
                    state->m_compositionMode ==
                        XPainterCompositionMode_SourceOver);
                return true;
            }
#if XPAINTER_CLIP_ON
            /* Pixel-exact fast paths for opaque solid fills rejected by
               the single-scissor path on clip grounds only (residual
               reduction 2026-09-28). SW reference here is the per-pixel
               loop below (spanFill is disabled for multi-rect regions):
               - empty clip (region.count<=0): SW paints nothing -> no-op,
                 bit-exact.
               - identity/integer-translation + region rects: SW writes the
                 exact opaque color on deviceRect N each region rect
                 (putPixel region membership over integer rects); N
                 scissored opaque GPU fillRects cover the same integer
                 pixel set with the same exact color. Pattern brush / clip
                 path / RasterOp / semi-transparent / fractional
                 translation all keep the software local submit.
               XGPU_FILLRECT_MULTI=0 = behavior fallback switch. */
            if (!clipOk && compOk &&
                (color >> 24) == 0xffu && state->m_opacity == 1.0f &&
                tx == (float)(int)tx && ty == (float)(int)ty &&
                xgpu_fillrect_multi_enabled()
#if XPAINTER_PATH_ON
                && !state->m_hasClipPath
#endif /* XPAINTER_PATH_ON */
            )
            {
#if XPAINTER_CLIP_REGION_ON
                if (state->m_clipRegion.count <= 0)
                    return true; /* empty region clips everything away. */
                painterGpuBatchFlush(); /* pending batch first, keep order. */
                {
                    int recti;
                    for (recti = 0; recti < state->m_clipRegion.count;
                         ++recti)
                    {
                        XGpuRenderBackend_setClipRect(
                            self->m_gpuBackend,
                            &state->m_clipRegion.rects[recti]);
                        XGpuRenderBackend_fillRect(
                            self->m_gpuBackend, &deviceRect, color,
                            state->m_opacity,
                            state->m_compositionMode ==
                                XPainterCompositionMode_SourceOver);
                    }
                }
                return true;
#else
                if (state->m_clipRect.width <= 0 ||
                    state->m_clipRect.height <= 0)
                    return true; /* zero clipRect clips everything away. */
#endif /* XPAINTER_CLIP_REGION_ON */
            }
#endif /* XPAINTER_CLIP_ON */
        }
        /* 非快速路径（多矩形裁剪/RasterOp 合成/半透明 SYNC 等会话仍活跃
           的形态）：软件光栅局部提交，GPU 会话不降级。
           [2026-12-08 体检补] 上方复杂变换腿已 painterGpuFallback（会话
           收口+置降级），此处若不再判 m_gpuActive，局部提交入口对
           !m_gpuActive 直接返回 false ⇒ 本 fillRect 既不进 GPU 也不进
           软件（首触发帧该矩形丢内容；DPR>1 窗口每个 painter 的首个
           fillRect 都会踩）。置 false 落到下方纯软件路径补画。 */
        if (self->m_gpuActive)
        {
            PainterGpuFillRectArgs args;
            if (xpainter_prof_requested())
                ++g_xpainterProf.m_bdFillRect;
            args.m_rect = *rect;
            args.m_color = color;
            return painterGpuSubmitSoftwareCommand(
                self, painterGpuFillRectCommand, &args);
        }
    }
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
    if (!painterEffectiveTransform(state, &transform))
        return false;
    effective = painterApplyOpacity(color, state->m_opacity);
    /* 纯色填充的 span 快速路径：恒等/纯平移变换 + 单矩形裁剪（或无
       裁剪）时用「填充矩形 ∩ 裁剪盒」整段处理，避免逐像素逆映射。
       不透明色（Source / 不透明 SourceOver）走 XImage_fillRect 整块
       直写；半透明 SourceOver 走预乘混合行循环——此前半透明填充
       （如图表面积系列的 0x55 透明度）逐像素调用 putPixel，最大化
       下面积填充 19ms/帧，是图表页 30FPS 的主因。混合算式与
       painterComposeColor 的 SourceOver 分支逐位一致。
       多矩形裁剪区域仍走下方逐像素路径（由 putPixel 的区域判定兜底）。 */
    {
        float tx = 0.0f;
        float ty = 0.0f;
        bool simpleTransform = painterMatrixAxisShift(&transform, &tx, &ty);
        bool simpleScale = false;
        if (!simpleTransform &&
                 state->m_devicePixelRatio != 1.0f &&
                 painterMatrixAxisAlignedScale(&transform))
        {
            /* DPR 纯轴对齐缩放快速路径（Qt raster 引擎对纯平移/缩放
               矩形按设备坐标整段填充）：仅状态 DPR≠1 放行——dpr=1 的
               世界/视图缩放保持旧逐像素逆映射口径，逐位零回归。允许
               X/Y 非等比（轴对齐矩形映射后仍为轴对齐矩形，两角正映射
               即得设备包围盒）。缩放分支在下方以 simpleScale 门控，
               单位/平移子分支的算式逐字未动。 */
            simpleScale = true;
        }
        if ((simpleTransform || simpleScale) &&
            !painterPatternActive(self))
    {
        bool spanFill =
            state->m_compositionMode == XPainterCompositionMode_Source ||
            (state->m_compositionMode == XPainterCompositionMode_SourceOver &&
             ((effective >> 24) == 255u));
        bool blendFill =
            state->m_compositionMode == XPainterCompositionMode_SourceOver &&
            ((effective >> 24) != 255u) && ((effective >> 24) != 0u);
#if XPAINTER_CLIP_ON
        if (spanFill && state->m_hasClip)
        {
#if XPAINTER_CLIP_REGION_ON
            /* setClipRect 维护的区域恒为单矩形且等于 m_clipRect；
               setClipRegion 的多矩形区域退回逐像素路径。 */
            spanFill = state->m_clipRegion.count <= 1;
#else
            spanFill = true;
#endif /* XPAINTER_CLIP_REGION_ON */
#if XPAINTER_PATH_ON
            /* 精确路径裁剪：整段 fillRect 会越过曲线边界，退回逐像素
               putPixel（其内做掩码与运算）。 */
            if (state->m_hasClipPath)
                spanFill = false;
#endif /* XPAINTER_PATH_ON */
        }
        if (blendFill && state->m_hasClip)
        {
#if XPAINTER_CLIP_REGION_ON
            blendFill = state->m_clipRegion.count <= 1;
#else
            blendFill = true;
#endif /* XPAINTER_CLIP_REGION_ON */
#if XPAINTER_PATH_ON
            if (state->m_hasClipPath)
                blendFill = false;
#endif /* XPAINTER_PATH_ON */
        }
#endif /* XPAINTER_CLIP_ON */
        if (spanFill || blendFill)
        {
            XRect target = *rect;
            if (simpleScale)
            {
                /* DPR 纯缩放：矩形两角正映射到设备坐标（右/下开边同
                   映），floor/ceil 取全幅覆盖——dpr 整数（2/3）时两角
                   恰为整数，floor/ceil 恒等；分数 dpr（1.25/1.5）外扩
                   到完整覆盖像素，与逐像素逆映射路径的
                   painterFloorClamp/painterCeilClamp 取整口径一致。
                   允许 X/Y 非等比（painterMatrixAxisAlignedScale 只
                   校验正有限 + 无旋转/剪切/透视），X/Y 各用本轴尺度。
                   与 Qt 的取整差（有意偏差，Qt68 对齐扫描 2026-11-12
                   low 项核实结论）：Qt raster 对 TxScale 矩形走
                   toNormalizedFillRect（qpaintengine_raster.cpp:1609-
                   1622）两角 qRound 构成排他矩形——右/下边缘落非整数
                   时与本式的输出差 ≤1px（qRound 随缘可缩、本式恒全
                   覆盖）；Qt 随后在 fillRect_normalized（:1383-1395）
                   与设备矩形求交——该步的本侧等价物是
                   painterRaster_blendFillRect 入口的图像边界钳位（透明
                   快路径 XImage_fillRect 内部自钳位）。本式不随缘收缩
                   是「宁多勿缺」的全覆盖口径：分数 dpr 下逐像素回退
                   路径按像素中心采样，本式只多画 ≤1px 裙边不缺行；
                   分数带观感基线（2026-11-09/10 DPR 观感根修取证）
                   按本式建立，改 qRound 需整批像素复验，故保留本式
                   并在此注明差异。 */
                float fx1 = (float)rect->x * transform.m11 + transform.dx;
                float fx2 = (float)(rect->x + rect->width) *
                            transform.m11 + transform.dx;
                float fy1 = (float)rect->y * transform.m22 + transform.dy;
                float fy2 = (float)(rect->y + rect->height) *
                            transform.m22 + transform.dy;
                target.x = (int)floorf(fx1);
                target.y = (int)floorf(fy1);
                target.width = (int)ceilf(fx2) - target.x;
                target.height = (int)ceilf(fy2) - target.y;
            }
            else if (tx != 0.0f || ty != 0.0f)
            {
                target.x += (int)tx;
                target.y += (int)ty;
            }
#if XPAINTER_CLIP_ON
            if (state->m_hasClip)
                target = XRect_intersected(&target, &state->m_clipRect);
#endif /* XPAINTER_CLIP_ON */
            /* 表面裁剪：paintTree 按脏区设置，填充自动限幅在脏区内。 */
            if (g_surfaceClipActive && self->m_image == g_surfaceClipImage)
                target = XRect_intersected(&target, &g_surfaceClipRect);
            if (target.width > 0 && target.height > 0)
            {
                if (spanFill)
                {
                    XImage_fillRect(self->m_image, &target, effective);
                    return true;
                }
                /* 半透明混合行循环只支持预乘 ARGB32 目标；其它格式
                   返回 false 后必须继续走逐像素路径（此前直接 return
                   true 会静默丢弃整块填充）。 */
                if (painterRaster_blendFillRect(self->m_image, &target,
                                                effective))
                    return true;
            }
            else
                return true;
        }
    }
    }
    if (!painterMapRectCorners(&transform, rect,
                               &minX, &minY, &maxX, &maxY))
        return false;
    if (!painterMatrixInvert(&transform, &inverse))
        return false;
    px0 = painterFloorClamp(minX, XImage_width(self->m_image) - 1);
    py0 = painterFloorClamp(minY, XImage_height(self->m_image) - 1);
    px1 = painterCeilClamp(maxX, XImage_width(self->m_image));
    py1 = painterCeilClamp(maxY, XImage_height(self->m_image));
#if XPAINTER_CLIP_ON
    /* 裁剪激活时先把扫描范围收缩到裁剪包围盒（设备坐标）：多矩形区域
       仍由 putPixel 的逐像素判定兜底，包围盒收缩只少不漏。对标 Qt
       raster 引擎按裁剪盒截取填充扫描，大矩形填充不再对裁剪外像素
       做逆映射与成员判定。 */
    if (state->m_hasClip)
    {
        int cx1 = state->m_clipRect.x + state->m_clipRect.width;
        int cy1 = state->m_clipRect.y + state->m_clipRect.height;
        if (px0 < state->m_clipRect.x) px0 = state->m_clipRect.x;
        if (py0 < state->m_clipRect.y) py0 = state->m_clipRect.y;
        if (px1 > cx1) px1 = cx1;
        if (py1 > cy1) py1 = cy1;
    }
#endif /* XPAINTER_CLIP_ON */
    {
        int py;
        for (py = py0; py < py1; ++py)
        {
            int px;
            for (px = px0; px < px1; ++px)
            {
                float ux, uy;
                if (!painterMapPoint(&inverse, px + 0.5f, py + 0.5f, &ux, &uy))
                    continue;
                if (ux >= (float)rect->x &&
                    ux < (float)rect->x + rect->width &&
                    uy >= (float)rect->y &&
                    uy < (float)rect->y + rect->height)
                {
                    /* 标准图案画刷：图案位为 0 的像素保留目标。 */
                    if (!painterPatternBit(self, px, py))
                        continue;
                    painterRaster_putPixel(self, px, py, effective);
                }
            }
        }
    }
    return true;
}

/**
 * @brief      软件光栅绘制图像（最近邻采样，支持变换）。
 */
static bool painterRaster_blitImageRegion(XPainter* self, const XImage* image,
                                          int sx0, int sy0,
                                          int dx0, int dy0,
                                          int cw, int ch,
                                          uint8_t opacity,
                                          XPainterCompositionMode mode)
{
    XImageFormat srcFormat;
    XImageFormat dstFormat;
    const uint8_t* src;
    uint8_t* dst;
    int srcBpl;
    int dstBpl;
    int destW;
    int destH;
    int sy;
    /* 行级内核分派标志（普通 int，非 XPAINTER_ON 构建恒为 0 → 既有
       格式门逐字不变）；ops 取一次存局部，行循环内不再调 forFormat。 */
    int kernelBlit = 0;
#if XPAINTER_ON
    const XRenderKernelOps* kernelOps = NULL;
#endif /* XPAINTER_ON */
    if (!self || !self->m_image || !image) return false;
    if (cw <= 0 || ch <= 0) return true;
    if (mode != XPainterCompositionMode_Source &&
        (mode != XPainterCompositionMode_SourceOver || opacity != 255u))
        return false;
    srcFormat = XImage_format(image);
    dstFormat = XImage_format(self->m_image);
#if XPAINTER_ON
    /* 对标 Skia blitter 按目标格式分派 / LVGL blend_to_rgb565：目标为
       非预乘格式（RGB565 等）且注册了行级 blit/blend 内核时，放宽下方
       ARGB32 系快路径格式门，行循环内按 blitSpan/blendSpan/逐像素
       兜底处理；源行保持 uint32_t 规范色（ARGB32/ARGB32_Prem/RGB32，
       三者均在既有 switch 白名单内）。 */
    kernelOps = XRenderKernel_forFormat(dstFormat);
    kernelBlit =
        dstFormat != XImageFormat_ARGB32_Premultiplied &&
        (srcFormat == XImageFormat_ARGB32 ||
         srcFormat == XImageFormat_ARGB32_Premultiplied ||
         srcFormat == XImageFormat_RGB32) &&
        kernelOps != NULL;
#endif /* XPAINTER_ON */
    /* 同格式 RGB16（565→565）行级直拷：静态层缓存（§10.2）命中 blit 在
     * RGB16 表面组合下源/目标同为 565，此处无 uint32 规范色可喂内核
     * （契约源行为 ARGB32 系），直接按行 memcpy——与逐像素
     * writePixelValue 位等价（565 位复制展开再截断回 565 无损），省去
     * 逐像素展开/压缩循环（对标 Skia S32A_D16 的同格式 memcpy 捷径）。 */
    if (!kernelBlit && srcFormat == dstFormat &&
        srcFormat == XImageFormat_RGB16)
    {
        int dstBpp2 = XImage_depth(self->m_image) / 8;
        const uint8_t* sRow;
        uint8_t* dRow;
        int sy2;
        if (dstBpp2 != 2) return false;
        src = XImage_constBits(image);
        dst = XImage_bits(self->m_image);
        if (!src || !dst) return false;
        srcBpl = XImage_bytesPerLine(image);
        dstBpl = XImage_bytesPerLine(self->m_image);
        destW = XImage_width(self->m_image);
        destH = XImage_height(self->m_image);
        if (dx0 < 0) { sx0 -= dx0; cw += dx0; dx0 = 0; }
        if (dy0 < 0) { sy0 -= dy0; ch += dy0; dy0 = 0; }
        if (dx0 + cw > destW) cw = destW - dx0;
        if (dy0 + ch > destH) ch = destH - dy0;
        if (cw <= 0 || ch <= 0) return true;
        if (srcBpl < (sx0 + cw) * 2 || dstBpl < (dx0 + cw) * 2) return false;
        for (sy2 = 0; sy2 < ch; ++sy2)
        {
            sRow = src + (size_t)(sy0 + sy2) * (size_t)srcBpl +
                   (size_t)sx0 * 2u;
            dRow = dst + (size_t)(dy0 + sy2) * (size_t)dstBpl +
                   (size_t)dx0 * 2u;
            XMemcpy(dRow, sRow, (size_t)cw * 2u);
        }
        return true;
    }
    if (!kernelBlit && srcFormat != dstFormat &&
        !((srcFormat == XImageFormat_ARGB32 &&
           dstFormat == XImageFormat_ARGB32_Premultiplied) ||
          (srcFormat == XImageFormat_ARGB32_Premultiplied &&
           dstFormat == XImageFormat_ARGB32)))
        return false;
    switch (srcFormat)
    {
        case XImageFormat_ARGB32:
        case XImageFormat_ARGB32_Premultiplied:
        case XImageFormat_RGB32:
        case XImageFormat_RGBX8888:
            break;
        default:
            return false;
    }
    src = XImage_constBits(image);
    dst = XImage_bits(self->m_image);
    if (!src || !dst) return false;
    srcBpl = XImage_bytesPerLine(image);
    dstBpl = XImage_bytesPerLine(self->m_image);
    destW = XImage_width(self->m_image);
    destH = XImage_height(self->m_image);
    /* 与表面裁剪求交（源偏移同步平移；仅上屏目标，离屏缓存不受限）。 */
    if (g_surfaceClipActive && self->m_image == g_surfaceClipImage)
    {
        if (dx0 < g_surfaceClipRect.x)
        {
            sx0 += g_surfaceClipRect.x - dx0;
            cw -= g_surfaceClipRect.x - dx0;
            dx0 = g_surfaceClipRect.x;
        }
        if (dy0 < g_surfaceClipRect.y)
        {
            sy0 += g_surfaceClipRect.y - dy0;
            ch -= g_surfaceClipRect.y - dy0;
            dy0 = g_surfaceClipRect.y;
        }
        if (dx0 + cw > g_surfaceClipRect.x + g_surfaceClipRect.width)
            cw = g_surfaceClipRect.x + g_surfaceClipRect.width - dx0;
        if (dy0 + ch > g_surfaceClipRect.y + g_surfaceClipRect.height)
            ch = g_surfaceClipRect.y + g_surfaceClipRect.height - dy0;
    }
    /* 与目标图像边界求交（源偏移同步平移，保证字节偏移不越界）。 */
    if (dx0 < 0) { sx0 -= dx0; cw += dx0; dx0 = 0; }
    if (dy0 < 0) { sy0 -= dy0; ch += dy0; dy0 = 0; }
    if (dx0 + cw > destW) cw = destW - dx0;
    if (dy0 + ch > destH) ch = destH - dy0;
    if (cw <= 0 || ch <= 0) return true;
    if (srcBpl < (sx0 + cw) * 4) return false;
    /* 内核路径按目标格式实际字节深校验目标行宽（RGB565 为 2 字节），
       不能沿用下方 4 字节口径。 */
    if (kernelBlit)
    {
        int dstBpp = XImage_depth(self->m_image) / 8;
        if (dstBpp <= 0 || dstBpl < (dx0 + cw) * dstBpp) return false;
    }
    else if (dstBpl < (dx0 + cw) * 4)
        return false;
#if XPAINTER_ON
    if (kernelBlit)
    {
        /* 对标 Skia blitter 按目标格式分派 / LVGL blend_to_rgb565：
           行级内核搬移/混合——行内源 alpha 全 255（含 RGB32 与 Source
           替换语义）走 blitSpan 直拷压缩，预乘半透明行走 blendSpan，
           其余（非预乘半透明行）退逐像素 putPixel 保持既有颜色语义；
           槽位缺省（NULL）时同样逐像素兜底。 */
        for (sy = 0; sy < ch; ++sy)
        {
            const uint32_t* srcRow = (const uint32_t*)(src +
                (size_t)(sy + sy0) * (size_t)srcBpl + (size_t)sx0 * 4u);
            uint8_t* dstRow = dst + (size_t)(sy + dy0) * (size_t)dstBpl;
            bool rowOpaque = true;
            int px;
            if (srcFormat != XImageFormat_RGB32)
            {
                for (px = 0; px < cw; ++px)
                {
                    if (((srcRow[px] >> 24u) & 0xffu) != 0xffu)
                    {
                        rowOpaque = false;
                        break;
                    }
                }
            }
            if (rowOpaque && kernelOps->blitSpan)
                kernelOps->blitSpan(dstRow, dx0, srcRow, 0, cw);
            else if (!rowOpaque &&
                     mode == XPainterCompositionMode_SourceOver &&
                     srcFormat == XImageFormat_ARGB32_Premultiplied &&
                     kernelOps->blendSpan)
                kernelOps->blendSpan(dstRow, dx0, srcRow, 0, cw);
            else
                for (px = 0; px < cw; ++px)
                    painterRaster_putPixel(self, dx0 + px, dy0 + sy,
                                           srcRow[px]);
        }
        return true;
    }
#endif /* XPAINTER_ON */
    for (sy = 0; sy < ch; ++sy)
    {
        const uint32_t* srcRow = (const uint32_t*)(src +
            (size_t)(sy + sy0) * (size_t)srcBpl + (size_t)sx0 * 4u);
        uint32_t* dstRow = (uint32_t*)(dst +
            (size_t)(sy + dy0) * (size_t)dstBpl + (size_t)dx0 * 4u);
        if (mode == XPainterCompositionMode_Source &&
            srcFormat == dstFormat)
        {
            XMemcpy(dstRow, srcRow, (size_t)cw * 4u);
            continue;
        }
        /* 预乘 SourceOver 紧致混合循环（对标 Qt raster 的 blend 覆盖：
           0/255 alpha 快速分支 + 中间 alpha 整数混合）。半透明源此前
           逐像素退化为 putPixel 函数调用（180x54 实测约 2ms/帧）。 */
        if (mode == XPainterCompositionMode_SourceOver &&
            srcFormat == XImageFormat_ARGB32_Premultiplied &&
            dstFormat == XImageFormat_ARGB32_Premultiplied)
        {
            int px;
            for (px = 0; px < cw; ++px)
            {
                uint32_t s = srcRow[px];
                uint32_t sa = (s >> 24u) & 0xffu;
                if (sa == 255u)
                    dstRow[px] = s;
                else if (sa != 0u)
                {
                    uint32_t ia = 255u - sa;
                    uint32_t d = dstRow[px];
                    uint32_t da = (d >> 24u) & 0xffu;
                    uint32_t dr = (((d >> 16u) & 0xffu) * ia + 127u) / 255u;
                    uint32_t dg = (((d >> 8u) & 0xffu) * ia + 127u) / 255u;
                    uint32_t db = ((d & 0xffu) * ia + 127u) / 255u;
                    uint32_t r = ((s >> 16u) & 0xffu) + dr;
                    uint32_t g = ((s >> 8u) & 0xffu) + dg;
                    uint32_t b = (s & 0xffu) + db;
                    /* Porter-Duff Over 的 alpha 同式：outA = sa + da×ia。
                     * 修复前写死 0xFF 只对不透明目标成立——半透明预乘源
                     * 叠到透明/半透明目标时输出 alpha 被抬成 255（投影/
                     * 模糊边带的半透明在回贴后变不透明；2026-11-11 对齐
                     * 测试 XGraphicsBlurEffect ⑤ 实测控件边缘 alpha 255，
                     * Qt 实测 139）。 */
                    uint32_t oa = sa + (da * ia + 127u) / 255u;
                    dstRow[px] = (oa << 24u) | (r << 16u) | (g << 8u) | b;
                }
            }
            continue;
        }
        {
            int px;
            bool rowOpaque = true;
            for (px = 0; px < cw; ++px)
            {
                if (((srcRow[px] >> 24u) & 0xffu) != 0xffu)
                {
                    rowOpaque = false;
                    break;
                }
            }
            if (rowOpaque)
            {
                XMemcpy(dstRow, srcRow, (size_t)cw * 4u);
            }
            else
            {
                for (px = 0; px < cw; ++px)
                    painterRaster_putPixel(self, dx0 + px, dy0 + sy,
                                           srcRow[px]);
            }
        }
    }
    return true;
}

/**
 * @brief      双线性采样源图像（对标 Qt SmoothPixmapTransform 渲染提示）。
 * @details    fx/fy 为连续源坐标，读取 floor(fx),floor(fy) 起的 2x2 邻域
 *             并按小数权重加权：p = Σ p(i,j)·wx(i)·wy(j)（wx/wy 为该轴
 *             小数部分，四角权重 (1-w)(1-h)、w(1-h)、(1-w)h、wh）。
 *             邻域坐标逐轴钳位到 [minX,maxX]×[minY,maxY]——右/下边缘
 *             复制相邻内点，与 Qt raster 引擎 fetchBilinear 的边界处理
 *             一致。像素统一经 XImage_pixel 读取（全部 XImage 像素格式
 *             均转换为直通 ARGB32），插值也在直通 ARGB 空间进行，与既有
 *             putPixel/透明度合成管线的颜色语义保持一致。
 * @param image 源图像（非空）。
 * @param fx/fy 连续源坐标。
 * @param minX/minY/maxX/maxY 邻域钳位范围（闭区间，须落在图像内）。
 * @return 插值后的 ARGB32 颜色。
 */
static uint32_t painterRaster_sampleBilinear(const XImage* image,
                                             float fx, float fy,
                                             int minX, int minY,
                                             int maxX, int maxY)
{
    int x0, y0, x1, y1;
    float wx, wy;
    uint32_t p00, p10, p01, p11;
    float w00, w10, w01, w11;
    float a, r, g, b;
    if (!image) return 0u;
    /* 先钳位采样点本身，再取 2x2 邻域并逐轴钳位到闭区间内。 */
    if (fx < (float)minX) fx = (float)minX;
    if (fy < (float)minY) fy = (float)minY;
    if (fx > (float)maxX) fx = (float)maxX;
    if (fy > (float)maxY) fy = (float)maxY;
    x0 = (int)floorf(fx);
    y0 = (int)floorf(fy);
    wx = fx - (float)x0;
    wy = fy - (float)y0;
    x1 = x0 + 1 > maxX ? maxX : x0 + 1;
    y1 = y0 + 1 > maxY ? maxY : y0 + 1;
    p00 = XImage_pixel(image, x0, y0);
    p10 = XImage_pixel(image, x1, y0);
    p01 = XImage_pixel(image, x0, y1);
    p11 = XImage_pixel(image, x1, y1);
    w00 = (1.0f - wx) * (1.0f - wy);
    w10 = wx * (1.0f - wy);
    w01 = (1.0f - wx) * wy;
    w11 = wx * wy;
    a = (float)((p00 >> 24) & 0xffu) * w00 + (float)((p10 >> 24) & 0xffu) * w10 +
        (float)((p01 >> 24) & 0xffu) * w01 + (float)((p11 >> 24) & 0xffu) * w11;
    r = (float)((p00 >> 16) & 0xffu) * w00 + (float)((p10 >> 16) & 0xffu) * w10 +
        (float)((p01 >> 16) & 0xffu) * w01 + (float)((p11 >> 16) & 0xffu) * w11;
    g = (float)((p00 >> 8) & 0xffu) * w00 + (float)((p10 >> 8) & 0xffu) * w10 +
        (float)((p01 >> 8) & 0xffu) * w01 + (float)((p11 >> 8) & 0xffu) * w11;
    b = (float)(p00 & 0xffu) * w00 + (float)(p10 & 0xffu) * w10 +
        (float)(p01 & 0xffu) * w01 + (float)(p11 & 0xffu) * w11;
    /* 权重和恒为 1，结果不会越过 0..255；钳位仅防御浮点舍入误差。 */
    {
        int ai = (int)(a + 0.5f);
        int ri = (int)(r + 0.5f);
        int gi = (int)(g + 0.5f);
        int bi = (int)(b + 0.5f);
        if (ai < 0) ai = 0; else if (ai > 255) ai = 255;
        if (ri < 0) ri = 0; else if (ri > 255) ri = 255;
        if (gi < 0) gi = 0; else if (gi > 255) gi = 255;
        if (bi < 0) bi = 0; else if (bi > 255) bi = 255;
        return ((uint32_t)ai << 24) | ((uint32_t)ri << 16) |
               ((uint32_t)gi << 8) | (uint32_t)bi;
    }
}

static bool painterRaster_drawImage(XPainter* self, const XImage* image,
                                    int x, int y)
{
    XPainterState* state;
    XImageTransform transform;
    int width;
    int height;
    uint8_t opacity;
    if (!self || !self->m_image || !image) return false;
    width = XImage_width(image);
    height = XImage_height(image);
    if (width <= 0 || height <= 0) return true;
    state = &self->m_state;
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    if (self->m_gpuActive)
    {
        bool clipOk = true;
        bool compOk = state->m_compositionMode == XPainterCompositionMode_Source ||
                      state->m_compositionMode == XPainterCompositionMode_SourceOver;
        float tx = 0.0f;
        float ty = 0.0f;
        if (!painterEffectiveTransform(state, &transform))
            return false;
        /* [全部 GPU M2a 2026-11-22] 恒等或**整数平移**都走 GPU 1:1 贴图。
           此前只接恒等 ⇒ 控件 paintEvent 普遍的 translate 使缓存图/图表
           静态层每帧落入软件局部提交（图表页 bdImg≈1200/5s）。平移取整
           口径与下方软件 blit 的 `x + (int)tx` 完全一致 ⇒ 逐位相同。 */
        if (painterMatrixAxisShift(&transform, &tx, &ty))
        {
#if XPAINTER_CLIP_ON
            if (state->m_hasClip)
            {
#if XPAINTER_CLIP_REGION_ON
                /* 单矩形 region 可用 scissor（与 fillRect 快路径同口径）：
                   表面裁剪恒以单矩形 region 播种（begin_image），此前
                   一律拒收使控件缓存贴图系统性落入软件局部提交
                   （2026-09-24 复核确认 #32）。 */
                if (!XRegion_isEmpty(&state->m_clipRegion) &&
                    state->m_clipRegion.count > 1)
                    clipOk = false;
                else
#endif /* XPAINTER_CLIP_REGION_ON */
                if (state->m_clipRect.width <= 0 || state->m_clipRect.height <= 0)
                    clipOk = false;
#if XPAINTER_PATH_ON
                /* 路径裁剪：GPU 贴图无路径掩码 → 软件局部提交。 */
                if (state->m_hasClipPath)
                    clipOk = false;
#endif /* XPAINTER_PATH_ON */
            }
#endif /* XPAINTER_CLIP_ON */
            if (clipOk && compOk)
            {
                painterGpuBatchFlush(); /* 批量：待定批先回 FBO，再设裁剪。 */
#if XPAINTER_CLIP_ON
                {
                    /* 裁剪矩形：单矩形 region 优先（精确），否则包围矩形。 */
                    XRect clipDevice = state->m_clipRect;
#if XPAINTER_CLIP_REGION_ON
                    if (state->m_hasClip &&
                        state->m_clipRegion.count == 1)
                        clipDevice = state->m_clipRegion.rects[0];
#endif /* XPAINTER_CLIP_REGION_ON */
                    XGpuRenderBackend_setClipRect(
                        self->m_gpuBackend,
                        state->m_hasClip ? &clipDevice : NULL);
                }
#else
                XGpuRenderBackend_setClipRect(self->m_gpuBackend, NULL);
#endif /* XPAINTER_CLIP_ON */
                if (XGpuRenderBackend_drawImage(
                        self->m_gpuBackend, image, x + (int)tx, y + (int)ty,
                        width, height, state->m_opacity,
                        state->m_compositionMode ==
                            XPainterCompositionMode_SourceOver))
                    return true;
            }
        }
        /* 不支持的形态（复杂变换/合成）：软件光栅局部提交。 */
        {
            PainterGpuImageArgs args;
            if (xpainter_prof_requested())
                ++g_xpainterProf.m_bdImage;
            args.m_image = image;
            args.m_x = x;
            args.m_y = y;
            return painterGpuSubmitSoftwareCommand(
                self, painterGpuDrawImageCommand, &args);
        }
    }
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
    XPAINTER_GPU_FALLBACK(self);
    if (!painterEffectiveTransform(state, &transform))
        return false;
    opacity = painterOpacityByte(state->m_opacity);
    /* 恒等或整数平移 + 矩形裁剪：按行 memcpy 快速 blit（对标 Qt raster
       引擎对平移贴图的 aligned-blit 路径）。此前仅"恒等且无裁剪"才走
       blit，而控件 paintEvent 普遍 translate 到自身位置并裁剪到脏区，
       导致缓存图贴图全部落入逐像素 putPixel 循环（180x54 约 2ms）。 */
    float tx = 0.0f;
    float ty = 0.0f;
    if (painterMatrixAxisShift(&transform, &tx, &ty))
    {
        int bx = x + (int)tx;
        int by = y + (int)ty;
        int cw = width;
        int ch = height;
        int sx0 = 0;
        int sy0 = 0;
        int fastBlit = 1;
#if XPAINTER_CLIP_ON
        if (state->m_hasClip)
        {
            int cx0 = state->m_clipRect.x;
            int cy0 = state->m_clipRect.y;
            int cx1 = cx0 + state->m_clipRect.width;
            int cy1 = cy0 + state->m_clipRect.height;
#if XPAINTER_CLIP_REGION_ON
            /* 多矩形裁剪区域：整块 memcpy 快速 blit 只按包围盒 m_clipRect
               求交，会在区域缝隙处过绘——置 fastBlit=0 退回下方逐像素
               putPixel 兜底循环（其内 XRegion_contains 逐点判定），与
               fillRect 的 span/blend 快速路径 count<=1 门同构（对标 Qt
               raster 引擎 drawImage 对 clipRegion 多矩形的逐段处理）。 */
            if (state->m_clipRegion.count > 1)
                fastBlit = 0;
#endif /* XPAINTER_CLIP_REGION_ON */
            if (bx < cx0) { sx0 = cx0 - bx; cw -= sx0; bx = cx0; }
            if (by < cy0) { sy0 = cy0 - by; ch -= sy0; by = cy0; }
            if (bx + cw > cx1) cw = cx1 - bx;
            if (by + ch > cy1) ch = cy1 - by;
        }
        /* 表面裁剪兜底：paintEvent 内 setClipRect(Replace) 逃逸时仍限制
           在表面裁剪内（与 Qt systemClip 不可绕过一致）。仅上屏目标：
           离屏 painter（内容缓存/grab）的 m_image 不是主表面，不受主
           表面裁剪框钳位——与 putPixel/fillRect/blitImageRegion 同守
           卫（缺此判定会把过裁剪丢内容）。 */
        if (g_surfaceClipActive && self->m_image == g_surfaceClipImage)
        {
            int cx0 = g_surfaceClipRect.x;
            int cy0 = g_surfaceClipRect.y;
            int cx1 = cx0 + g_surfaceClipRect.width;
            int cy1 = cy0 + g_surfaceClipRect.height;
            if (bx < cx0) { sx0 = cx0 - bx; cw -= sx0; bx = cx0; }
            if (by < cy0) { sy0 = cy0 - by; ch -= sy0; by = cy0; }
            if (bx + cw > cx1) cw = cx1 - bx;
            if (by + ch > cy1) ch = cy1 - by;
        }
#endif /* XPAINTER_CLIP_ON */
        if (fastBlit && cw > 0 && ch > 0 &&
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
            /* 精确路径裁剪：整块 memcpy 快速 blit 会越过路径边界，
               退回逐像素 putPixel 兜底循环（掩码与运算）。 */
            !painterClipPathActive(self) &&
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
            painterRaster_blitImageRegion(self, image, sx0, sy0, bx, by,
                                          cw, ch, opacity,
                                          state->m_compositionMode))
            return true;
        /* 逐像素兜底：不透明度 <255、非 Source 系合成或多矩形裁剪等。
           循环界用双级裁剪收拢后的 cw/ch，源采样自 (sx0,sy0) 起步——
           与 blitImageRegion 的源/目标映射逐位一致（bx,by 已被裁剪推
           进到裁剪框，丢源补偿会把整幅图平移盖进脏区左上角：消息盒
           图标悬停残影根因，2026-09-29 复核）。图标与脏区不相交时
           cw/ch<=0，循环零次即不出像素。 */
        {
            int sy;
            for (sy = 0; sy < ch; ++sy)
            {
                int sx;
                for (sx = 0; sx < cw; ++sx)
                    painterRaster_putPixel(self, bx + sx, by + sy,
                        painterApplyOpacityByte(
                            XImage_pixel(image, sx0 + sx, sy0 + sy),
                            opacity));
            }
        }
        return true;
    }
    {
        XRect sourceRect;
        XImageTransform inverse;
        float minX, minY, maxX, maxY;
        int px0, py0, px1, py1;
#if XPAINTER_RENDERHINT_ON
        /* 对标 Qt SmoothPixmapTransform 渲染提示：本路径只承接旋转/
           缩放/切变/透视等复杂变换（恒等与平移 1:1 blit 已提前走
           快速路径），提示开启时逆映射出的连续源坐标改用双线性采样。 */
        bool smooth = (state->m_renderHints &
                       XPainterRenderHint_SmoothPixmapTransform) != 0;
#endif
        sourceRect.x = x;
        sourceRect.y = y;
        sourceRect.width = width;
        sourceRect.height = height;
        if (!painterMapRectCorners(&transform, &sourceRect,
                                   &minX, &minY, &maxX, &maxY))
            return false;
        if (!painterMatrixInvert(&transform, &inverse))
            return false;
        px0 = painterFloorClamp(minX, XImage_width(self->m_image) - 1);
        py0 = painterFloorClamp(minY, XImage_height(self->m_image) - 1);
        px1 = painterCeilClamp(maxX, XImage_width(self->m_image));
        py1 = painterCeilClamp(maxY, XImage_height(self->m_image));
        {
            int py;
            for (py = py0; py < py1; ++py)
            {
                int px;
                for (px = px0; px < px1; ++px)
                {
                    float ux, uy, sx, sy;
                    uint32_t sourcePixel;
                    if (!painterMapPoint(&inverse, px + 0.5f, py + 0.5f,
                                         &ux, &uy))
                        continue;
                    sx = ux - (float)x;
                    sy = uy - (float)y;
                    if (sx < 0.0f || sy < 0.0f ||
                        sx >= (float)width || sy >= (float)height)
                        continue;
#if XPAINTER_RENDERHINT_ON
                    if (smooth)
                        sourcePixel = painterRaster_sampleBilinear(
                            image, sx, sy, 0, 0, width - 1, height - 1);
                    else
#endif
                        sourcePixel = XImage_pixel(image, (int)sx, (int)sy);
                    painterRaster_putPixel(self, px, py,
                        painterApplyOpacityByte(sourcePixel, opacity));
                }
            }
        }
    }
    return true;
}

#if XPAINTER_IMAGE_RECT_ON
/**
 * @brief      drawImage 矩形重载经过 Qt 规则处理后的浮点参数。
 * @note       QRect 重载先转换为 QRectF；目标负宽高表示按源尺寸绘制，
 *             源非正宽高表示取到图像边缘，源越界则按比例裁剪目标区域。
 */
typedef struct XPainterImageRectParams
{
    float m_targetX;
    float m_targetY;
    float m_targetWidth;
    float m_targetHeight;
    float m_sourceX;
    float m_sourceY;
    float m_sourceWidth;
    float m_sourceHeight;
} XPainterImageRectParams;

/**
 * @brief      按 QPainter::drawImage(QRectF, QImage, QRectF) 规则整理参数。
 * @param targetRect 目标矩形。
 * @param image 源图像。
 * @param sourceRect 源矩形。
 * @param out 输出有效目标/源参数。
 * @return 有可绘制区域返回 true；整理后为空返回 false。
 */
static bool painterPrepareImageRect(const XRect* targetRect,
                                    const XImage* image,
                                    const XRect* sourceRect,
                                    XPainterImageRectParams* out)
{
    float imageWidth;
    float imageHeight;
    float imageScale;
    if (!targetRect || !image || !sourceRect || !out) return false;
    imageWidth = (float)XImage_width(image);
    imageHeight = (float)XImage_height(image);
    imageScale = XImage_devicePixelRatio(image);
    if (!(imageScale > 0.0f) || !isfinite(imageScale)) imageScale = 1.0f;
    out->m_targetX = (float)targetRect->x;
    out->m_targetY = (float)targetRect->y;
    out->m_targetWidth = (float)targetRect->width;
    out->m_targetHeight = (float)targetRect->height;
    out->m_sourceX = (float)sourceRect->x;
    out->m_sourceY = (float)sourceRect->y;
    out->m_sourceWidth = (float)sourceRect->width;
    out->m_sourceHeight = (float)sourceRect->height;

    /* Qt treats a non-positive source size as "to the image edge". */
    if (out->m_sourceWidth <= 0.0f)
        out->m_sourceWidth = imageWidth - out->m_sourceX;
    if (out->m_sourceHeight <= 0.0f)
        out->m_sourceHeight = imageHeight - out->m_sourceY;

    /* A negative target size requests the source extent at image scale. */
    if (out->m_targetWidth < 0.0f)
        out->m_targetWidth = out->m_sourceWidth / imageScale;
    if (out->m_targetHeight < 0.0f)
        out->m_targetHeight = out->m_sourceHeight / imageScale;

    /* Clip source on the left/top while preserving the source-to-target ratio. */
    if (out->m_sourceX < 0.0f)
    {
        float ratio = out->m_sourceX * out->m_targetWidth /
                      out->m_sourceWidth;
        out->m_targetX -= ratio;
        out->m_targetWidth += ratio;
        out->m_sourceWidth += out->m_sourceX;
        out->m_sourceX = 0.0f;
    }
    if (out->m_sourceY < 0.0f)
    {
        float ratio = out->m_sourceY * out->m_targetHeight /
                      out->m_sourceHeight;
        out->m_targetY -= ratio;
        out->m_targetHeight += ratio;
        out->m_sourceHeight += out->m_sourceY;
        out->m_sourceY = 0.0f;
    }

    /* Clip source on the right/bottom with the same proportional adjustment. */
    if (out->m_sourceX + out->m_sourceWidth > imageWidth)
    {
        float delta = out->m_sourceWidth - (imageWidth - out->m_sourceX);
        float ratio = delta * out->m_targetWidth / out->m_sourceWidth;
        out->m_sourceWidth -= delta;
        out->m_targetWidth -= ratio;
    }
    if (out->m_sourceY + out->m_sourceHeight > imageHeight)
    {
        float delta = out->m_sourceHeight - (imageHeight - out->m_sourceY);
        float ratio = delta * out->m_targetHeight / out->m_sourceHeight;
        out->m_sourceHeight -= delta;
        out->m_targetHeight -= ratio;
    }
    if (out->m_targetWidth == 0.0f || out->m_targetHeight == 0.0f ||
        out->m_sourceWidth <= 0.0f || out->m_sourceHeight <= 0.0f)
        return false;
    return isfinite(out->m_targetX) && isfinite(out->m_targetY) &&
           isfinite(out->m_targetWidth) && isfinite(out->m_targetHeight) &&
           isfinite(out->m_sourceX) && isfinite(out->m_sourceY) &&
           isfinite(out->m_sourceWidth) && isfinite(out->m_sourceHeight);
}

/** @brief 把浮点目标矩形四个角映射到设备空间并求包围盒。 */
static bool painterMapImageRectCorners(const XImageTransform* matrix,
                                       const XPainterImageRectParams* params,
                                       float* minX, float* minY,
                                       float* maxX, float* maxY)
{
    float xs[4];
    float ys[4];
    bool first = true;
    int i;
    if (!matrix || !params) return false;
    xs[0] = params->m_targetX;
    xs[1] = params->m_targetX + params->m_targetWidth;
    xs[2] = params->m_targetX;
    xs[3] = params->m_targetX + params->m_targetWidth;
    ys[0] = params->m_targetY;
    ys[1] = params->m_targetY;
    ys[2] = params->m_targetY + params->m_targetHeight;
    ys[3] = params->m_targetY + params->m_targetHeight;
    for (i = 0; i < 4; ++i)
    {
        float fx;
        float fy;
        if (!painterMapPoint(matrix, xs[i], ys[i], &fx, &fy)) return false;
        if (first)
        {
            if (minX) *minX = fx;
            if (minY) *minY = fy;
            if (maxX) *maxX = fx;
            if (maxY) *maxY = fy;
            first = false;
        }
        else
        {
            if (minX && fx < *minX) *minX = fx;
            if (maxX && fx > *maxX) *maxX = fx;
            if (minY && fy < *minY) *minY = fy;
            if (maxY && fy > *maxY) *maxY = fy;
        }
    }
    return true;
}

#if XPLATFORMINTEGRATION_ON && XGPU_ON
/**
 * @brief GPU 会话下的 drawImageRect 快速路径（源矩形 → 纹理 UV 子区间）。
 * @details 恒等/纯平移变换下目标矩形本就是轴对齐设备矩形，源矩形按
 *          **源图像实际像素尺寸**（XImage_width/Height；DPR≠1 的源图是
 *          device 像素而目标矩形是逻辑像素，除数不能假设 1:1）归一化为
 *          UV 子区间，经驱动 drawImageUv 子矩形采样一次性提交——替代整条
 *          命令的软件局部提交（暂存画布光栅 + 全帧读回/上传）。
 *          口径与 painterRaster_drawImage 的 GPU 快速路径同源：目标坐标经
 *          painterEffectiveTransform 折算设备空间，裁剪走
 *          painterGpuApplyStateClip（单矩形 scissor），合成仅
 *          Source/SourceOver，采样沿用驱动的最近邻纹理。
 * @param      self 绘制器（须 GPU 会话激活）。
 * @param      params 已按 Qt 规则整理的源/目标矩形。
 * @param      image 源图像（借用）。
 * @return     true 已由 drawImageUv 提交；false 表示本形态不支持或提交
 *             失败，调用方回退软件局部提交（行为与改前逐位一致）。
 */
static bool painterGpuDrawImageRect(XPainter* self,
                                    const XPainterImageRectParams* params,
                                    const XImage* image)
{
    XImageTransform transform;
    XImageFormat format;
    float tx = 0.0f;
    float ty = 0.0f;
    float x0;
    float y0;
    float x1;
    float y1;
    float u0;
    float v0;
    float u1;
    float v1;
    int imageWidth;
    int imageHeight;
    int targetX;
    int targetY;
    int targetWidth;
    int targetHeight;
    bool smooth = false;
    if (!self || !self->m_gpuActive || !self->m_gpuBackend ||
        !self->m_image || !params || !image)
        return false;
    if (self->m_state.m_compositionMode != XPainterCompositionMode_Source &&
        self->m_state.m_compositionMode != XPainterCompositionMode_SourceOver)
        return false;
    /* XGUI_GPU_SYNC=1（逐命令读回比对）保持既有局部提交口径。 */
    if (painterGpuSyncRequested()) return false;
    /* 驱动的源纹理上传只覆盖 32 位 BGRA 系布局；其余格式（索引/灰度/
       16 位等）无 GPU 采样保证 ⇒ 软件局部提交。 */
    format = XImage_format(image);
    if (format != XImageFormat_ARGB32 &&
        format != XImageFormat_ARGB32_Premultiplied)
        return false;
    imageWidth = XImage_width(image);
    imageHeight = XImage_height(image);
    if (imageWidth <= 0 || imageHeight <= 0) return false;
    if (!painterEffectiveTransform(&self->m_state, &transform)) return false;
    if (!painterMatrixAxisShift(&transform, &tx, &ty))
    {
        return false; /* 旋转/缩放/切变/透视：drawImageUv 只有轴对齐矩形。 */
    }
#if XPAINTER_RENDERHINT_ON
    /* [全部 GPU M2b 2026-11-22] 平滑缩放到 GPU：驱动以线性采样器/纹理
       过滤绘制（drawImageUvSmooth），替代「CPU 逐像素双线性 + 局部画布
       上传」。1:1 贴图仍走最近邻（软件路径同样最近邻）。与 CPU 双线性
       允许 ±1~2 量化差（感知判据）。 */
    smooth = (self->m_state.m_renderHints &
              XPainterRenderHint_SmoothPixmapTransform) != 0 &&
             (params->m_targetWidth != params->m_sourceWidth ||
              params->m_targetHeight != params->m_sourceHeight);
#endif /* XPAINTER_RENDERHINT_ON */
    x0 = params->m_targetX + tx;
    y0 = params->m_targetY + ty;
    x1 = params->m_targetX + params->m_targetWidth + tx;
    y1 = params->m_targetY + params->m_targetHeight + ty;
    /* 目标边必须落在整像素上且 float 精度可表示：drawImageUv 只有整数目标
       矩形，分数边取整会把 UV 拉伸到取整后的矩形上（采样错位）⇒ 回退。 */
    if (!isfinite(x0) || !isfinite(y0) || !isfinite(x1) || !isfinite(y1) ||
        fabsf(x0) > 8388608.0f || fabsf(x1) > 8388608.0f ||
        fabsf(y0) > 8388608.0f || fabsf(y1) > 8388608.0f)
        return false;
    targetX = painterRound(x0);
    targetY = painterRound(y0);
    targetWidth = painterRound(x1) - targetX;
    targetHeight = painterRound(y1) - targetY;
    if ((float)targetX != x0 || (float)targetY != y0 ||
        (float)(targetX + targetWidth) != x1 ||
        (float)(targetY + targetHeight) != y1 ||
        targetWidth <= 0 || targetHeight <= 0)
        return false;
    /* 源矩形 → UV 子区间：除数是源图像实际像素尺寸（DPR≠1 时即 device
       像素），与 drawImageUv 的归一化 0..1 约定一致；不假设源/目标 1:1。 */
    u0 = params->m_sourceX / (float)imageWidth;
    v0 = params->m_sourceY / (float)imageHeight;
    u1 = (params->m_sourceX + params->m_sourceWidth) / (float)imageWidth;
    v1 = (params->m_sourceY + params->m_sourceHeight) / (float)imageHeight;
    if (!isfinite(u0) || !isfinite(v0) || !isfinite(u1) || !isfinite(v1))
        return false;
    /* 源矩形已由 painterPrepareImageRect 裁进图像内；浮点舍入外溢钳位，
       与驱动 CLAMP_TO_EDGE 采样口径一致。 */
    if (u0 < 0.0f) u0 = 0.0f;
    if (v0 < 0.0f) v0 = 0.0f;
    if (u1 > 1.0f) u1 = 1.0f;
    if (v1 > 1.0f) v1 = 1.0f;
    if (!(u1 > u0) || !(v1 > v0)) return false;
    painterGpuBatchFlush(); /* 批量：待定批先回 FBO，再设裁剪。 */
    if (!painterGpuApplyStateClip(self)) return false;
    if (smooth)
    {
        /* 半纹素对齐：CPU 双线性以「整数源坐标 = 纹素中心」取值
           （painterRaster_sampleBilinear 的 floor(fx) 取邻域），而 GPU
           线性过滤采样坐标 = u*W - 0.5 ⇒ u 需加 0.5 纹素，否则缩放
           贴图整体偏半个纹素（实测 8x8→51x47 最大通道差 17）。 */
        float su0 = (params->m_sourceX + 0.5f) / (float)imageWidth;
        float sv0 = (params->m_sourceY + 0.5f) / (float)imageHeight;
        float su1 = (params->m_sourceX + params->m_sourceWidth + 0.5f) /
                    (float)imageWidth;
        float sv1 = (params->m_sourceY + params->m_sourceHeight + 0.5f) /
                    (float)imageHeight;
        if (su0 < 0.0f) su0 = 0.0f;
        if (sv0 < 0.0f) sv0 = 0.0f;
        /* 上界**不钳**：u1=(sx+sw+0.5)/W 在整幅源图上为 (W+0.5)/W > 1，
           钳到 1 会压缩 UV 线性映射（位置相关误差）。驱动 CLAMP_TO_EDGE
           会把超出部分夹到边缘，正好等价于软件双线性的边缘复制。 */
        return XGpuRenderBackend_drawImageUvSmooth(
            self->m_gpuBackend, image, targetX, targetY, targetWidth,
            targetHeight, su0, sv0, su1, sv1, self->m_state.m_opacity,
            self->m_state.m_compositionMode ==
                XPainterCompositionMode_SourceOver);
    }
    return XGpuRenderBackend_drawImageUv(
        self->m_gpuBackend, image, targetX, targetY, targetWidth,
        targetHeight, u0, v0, u1, v1, self->m_state.m_opacity,
        self->m_state.m_compositionMode ==
            XPainterCompositionMode_SourceOver);
}
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */

/**
 * @brief 软件光栅绘制图像目标/源矩形重载。
 * @details 目标矩形先经过当前有效变换映射到设备空间，再对每个目标
 *          像素逆变换回用户坐标并在源矩形内做最近邻采样。这样与
 *          painterRaster_drawImage 共用裁剪、透明度和合成路径，也能处理
 *          旋转、切变及透视矩阵；源矩形越界部分已在调用前按 Qt
 *          drawImage 比例裁剪，不会写入被裁掉的目标区域。
 */
static bool painterRaster_drawImageRect(XPainter* self,
                                        const XPainterImageRectParams* params,
                                        const XImage* image)
{
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    /* GPU 快速路径：恒等/平移变换走 drawImageUv 源矩形采样（见上）；复杂
       变换、平滑缩放、非 BGRA 系源图或驱动失败回退软件光栅局部提交
       （逐像素一致）。 */
    if (self->m_gpuActive)
    {
        PainterGpuImageRectArgs args;
        if (painterGpuDrawImageRect(self, params, image))
            return true;
        if (xpainter_prof_requested())
            ++g_xpainterProf.m_bdImage;
        args.m_params = params;
        args.m_image = image;
        return painterGpuSubmitSoftwareCommand(
            self, painterGpuDrawImageRectCommand, &args);
    }
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
    XImageTransform transform;
    XImageTransform inverse;
    float minX, minY, maxX, maxY;
    int px0, py0, px1, py1;
    uint8_t opacity;
    if (!self || !self->m_image || !params || !image)
        return false;
    if (!painterEffectiveTransform(&self->m_state, &transform) ||
        !painterMapImageRectCorners(&transform, params,
                               &minX, &minY, &maxX, &maxY) ||
        !painterMatrixInvert(&transform, &inverse))
        return false;
    px0 = painterFloorClamp(minX, XImage_width(self->m_image) - 1);
    py0 = painterFloorClamp(minY, XImage_height(self->m_image) - 1);
    px1 = painterCeilClamp(maxX, XImage_width(self->m_image));
    py1 = painterCeilClamp(maxY, XImage_height(self->m_image));
    opacity = painterOpacityByte(self->m_state.m_opacity);
    {
        int srcW = XImage_width(image);
        int srcH = XImage_height(image);
        int clampMinX, clampMaxX, clampMinY, clampMaxY;
        bool smooth = false;
#if XPAINTER_RENDERHINT_ON
        float ignoreTx, ignoreTy;
        /* 对标 Qt SmoothPixmapTransform：目标与源尺寸不等（缩放）或
           变换含旋转/切变/缩放分量时启用双线性；1:1 恒等/平移贴图
           （drawTiledPixmap 与 DPR=1 的 drawPixmapRect 等高频路径）
           保持最近邻零回归。 */
        smooth = (self->m_state.m_renderHints &
                  XPainterRenderHint_SmoothPixmapTransform) != 0;
        if (smooth &&
            params->m_targetWidth == params->m_sourceWidth &&
            params->m_targetHeight == params->m_sourceHeight &&
            painterMatrixAxisShift(&transform, &ignoreTx, &ignoreTy))
            smooth = false;
#endif
        /* 双线性邻域钳位范围：源矩形（已按 Qt 规则裁剪进图像内）经
           floor/ceil 外扩浮点误差后，与图像边界取交集。 */
        clampMinX = (int)floorf(params->m_sourceX);
        clampMaxX = (int)ceilf(params->m_sourceX + params->m_sourceWidth) - 1;
        clampMinY = (int)floorf(params->m_sourceY);
        clampMaxY = (int)ceilf(params->m_sourceY + params->m_sourceHeight) - 1;
        if (clampMinX < 0) clampMinX = 0;
        if (clampMinY < 0) clampMinY = 0;
        if (clampMaxX > srcW - 1) clampMaxX = srcW - 1;
        if (clampMaxY > srcH - 1) clampMaxY = srcH - 1;
        {
            int py;
            for (py = py0; py < py1; ++py)
            {
                int px;
                for (px = px0; px < px1; ++px)
                {
                float ux, uy;
                float tx, ty;
                float fx, fy;
                uint32_t sourcePixel;
                if (!painterMapPoint(&inverse, (float)px + 0.5f,
                                     (float)py + 0.5f, &ux, &uy))
                    continue;
                tx = (ux - params->m_targetX) / params->m_targetWidth;
                ty = (uy - params->m_targetY) / params->m_targetHeight;
                if (tx < 0.0f || tx >= 1.0f || ty < 0.0f || ty >= 1.0f)
                    continue;
                fx = params->m_sourceX + tx * params->m_sourceWidth;
                fy = params->m_sourceY + ty * params->m_sourceHeight;
                if (smooth)
                {
                    /* Qt raster sampling with SmoothPixmapTransform：
                       连续源坐标直接做双线性加权（邻域钳位见上）。 */
                    sourcePixel = painterRaster_sampleBilinear(
                        image, fx, fy, clampMinX, clampMinY,
                        clampMaxX, clampMaxY);
                }
                else
                {
                    /* Qt raster sampling floors source coordinates.  A C cast
                       would truncate -0.5 toward zero and incorrectly sample
                       pixel 0 for a source rectangle extending left/up. */
                    int sx = (int)floorf(fx);
                    int sy = (int)floorf(fy);
                    sourcePixel = 0u;
                    if (sx >= 0 && sy >= 0 && sx < srcW && sy < srcH)
                        sourcePixel = XImage_pixel(image, sx, sy);
                }
                painterRaster_putPixel(self, px, py,
                    painterApplyOpacityByte(sourcePixel,
                                            opacity));
                }
            }
        }
    }
    return true;
}
#endif /* XPAINTER_IMAGE_RECT_ON */

/** @brief 软件光栅保存状态。 */
static bool painterRaster_save(XPainter* self)
{
    return painterStatePush(self);
}

/** @brief 软件光栅恢复状态。 */
static bool painterRaster_restore(XPainter* self)
{
    if (!self || self->m_stateCount <= 0) return false;
    painterStatePop(self);
    return true;
}

/* ========== 指令录制后端 ========== */

#if XPAINTER_PATH_ON
/* 对标：路径派发原型依赖 XPainterPath/XPainterPathOp，与下方唯一
   调用点 painterRecord_drawPath 同守卫，全裁剪配置下类型不存在。 */
static bool painterPathDrawDispatch(XPainter* self, const XPainterPath* path,
                                    XPainterPathOp op, bool fill,
                                    bool stroke);
#endif /* XPAINTER_PATH_ON */

static bool painterRecord_drawLine(XPainter* self, int x1, int y1,
                                   int x2, int y2)
{
    /* 回放期间不得再记录（否则命令被追加回同一 Picture，形成无限
       自递归 → 栈溢出）；转为软件光栅实际绘制，即 Qt QPicture::play
       的语义——把命令画到目标设备。 */
    if (self && self->m_replaying)
        return painterRaster_drawLine(self, x1, y1, x2, y2);
    return self && self->m_picture &&
           XPicture_recordDrawLine(self->m_picture, x1, y1, x2, y2);
}

static bool painterRecord_fillRect(XPainter* self, const XRect* rect,
                                   uint32_t color)
{
    if (self && self->m_replaying)
        return painterRaster_fillRect(self, rect, color);
    return self && self->m_picture && rect &&
           XPicture_recordFillRect(self->m_picture, rect, color);
}

static bool painterRecord_drawImage(XPainter* self, const XImage* image,
                                    int x, int y)
{
    if (self && self->m_replaying)
        return painterRaster_drawImage(self, image, x, y);
    return self && self->m_picture && image &&
           XPicture_recordDrawImage(self->m_picture, image, x, y);
}

#if XPAINTER_SHAPE_ON
static bool painterRecord_drawShape(XPainter* self, XPainterShapeOp op,
                                    const XRect* rect, int startAngle,
                                    int spanAngle, bool filled,
                                    int xRadius, int yRadius)
{
    if (self && self->m_replaying)
    {
        /* 回放期间不得再记录；临时清空高层回调，让公共 API 走软件
           内联实现（XPainter_drawEllipse/Arc/Pie/Chord 的 m_drawShape
           为空分支），即 Qt QPicture::play 的语义。 */
        XPainterShapeOp saved = self->m_drawShape ? op : op;
        bool ok;
        self->m_drawShape = NULL;
        switch (op)
        {
            case XPainterShapeOp_Arc:
                ok = XPainter_drawArc(self, rect, startAngle, spanAngle);
                break;
            case XPainterShapeOp_Pie:
                ok = XPainter_drawPie(self, rect, startAngle, spanAngle);
                break;
            case XPainterShapeOp_Chord:
                ok = XPainter_drawChord(self, rect, startAngle, spanAngle);
                break;
            case XPainterShapeOp_Ellipse:
            default:
                ok = XPainter_drawEllipse(self, rect);
                break;
        }
        (void)saved;
        return ok;
    }
    return self && self->m_picture && rect &&
           XPicture_recordDrawShape(self->m_picture, (int)op, rect,
                                    startAngle, spanAngle, filled,
                                    xRadius, yRadius);
}
#endif /* XPAINTER_SHAPE_ON */

#if XPAINTER_POLYGON_ON
static bool painterRecord_drawPolyline(XPainter* self,
                                       const XPoint* points, int count)
{
    if (self && self->m_replaying)
    {
        bool ok;
        self->m_drawPolyline = NULL;
        ok = XPainter_drawPolyline(self, points, count);
        return ok;
    }
    return self && self->m_picture && points &&
           XPicture_recordDrawPolyline(self->m_picture, points, count);
}

static bool painterRecord_drawPolygon(XPainter* self,
                                      const XPoint* points, int count,
                                      bool filled,
                                      XPainterFillRule fillRule)
{
    if (self && self->m_replaying)
    {
        bool ok;
        self->m_drawPolygon = NULL;
        ok = XPainter_drawPolygon(self, points, count, fillRule);
        return ok;
    }
    return self && self->m_picture && points &&
           XPicture_recordDrawPolygon(self->m_picture, points, count,
                                      filled, (int)fillRule);
}

static bool painterRecord_drawPoints(XPainter* self,
                                     const XPoint* points, int count)
{
    if (self && self->m_replaying)
    {
        bool ok;
        self->m_drawPoints = NULL;
        ok = XPainter_drawPoints(self, points, count);
        return ok;
    }
    return self && self->m_picture && points &&
           XPicture_recordDrawPoints(self->m_picture, points, count);
}
#endif /* XPAINTER_POLYGON_ON */

#if XPAINTER_PATH_ON
static bool painterRecord_drawPath(XPainter* self, XPainterPathOp op,
                                   const XPainterPath* path)
{
    if (self && self->m_replaying)
        return painterPathDrawDispatch(self, path, op, op !=
                                       XPainterPathOp_Stroke,
                                       op != XPainterPathOp_Fill);
    return self && self->m_picture && path &&
           XPicture_recordDrawPath(self->m_picture, (int)op, path);
}
#endif /* XPAINTER_PATH_ON */

/**
 * @brief      录制保存：先把当前状态压栈，录制成功才保留。
 */
static bool painterRecord_save(XPainter* self)
{
    if (!self || !self->m_picture) return false;
    if (!painterStatePush(self)) return false;
    if (!XPicture_recordSave(self->m_picture))
    {
        painterStatePop(self);
        return false;
    }
    return true;
}

/**
 * @brief      录制恢复：校验栈非空后录制恢复指令，成功才弹栈。
 */
static bool painterRecord_restore(XPainter* self)
{
    if (!self || !self->m_picture) return false;
    if (self->m_stateCount <= 0) return false;
    if (!XPicture_recordRestore(self->m_picture)) return false;
    painterStatePop(self);
    return true;
}

/* Qt 的 QPicturePaintEngine 在画笔状态脏标志变化时会写入 PdcSetPen。
   XPainter 的便携流采用固定宽度快照，故即使可选的画笔样式能力被裁剪，
   基础颜色仍可跨配置回放。调用方已经先更新本地状态；记录失败不回滚
   setter 的 Qt 一致无返回值语义。 */
static void painterRecord_penState(XPainter* self)
{
    int style = 1;
    int width;
    int cap = 0x10;
    int join = 0x40;
    if (!self || self->m_deviceKind != XPainterDevice_Picture ||
        !self->m_picture)
        return;
    width = self->m_state.m_penWidth;
#if XPAINTER_PENSTYLE_ON
    style = (int)self->m_state.m_penStyle;
    cap = (int)self->m_state.m_penCap;
    join = (int)self->m_state.m_penJoin;
#endif /* XPAINTER_PENSTYLE_ON */
    (void)XPicture_recordSetPen(self->m_picture, self->m_state.m_penColor,
                                style, width, cap, join);
}

/* Qt 的 QPicturePaintEngine 在 DirtyOpacity 时写入 PdcSetOpacity。
   XPainter 采用有限的 float 状态，因此使用与当前状态相同的四字节
   便携表示；回放直接更新状态，避免在 Picture 后端再次追加命令。 */
static void painterRecord_opacity(XPainter* self)
{
    if (!self || self->m_deviceKind != XPainterDevice_Picture ||
        !self->m_picture)
        return;
    (void)XPicture_recordSetOpacity(self->m_picture, self->m_state.m_opacity);
}

/* Qt 的 QPicturePaintEngine 在 DirtyCompositionMode 时写入
   PdcSetCompositionMode；有效枚举范围由 XPainter setter 先行校验。 */
static void painterRecord_compositionMode(XPainter* self)
{
    if (!self || self->m_deviceKind != XPainterDevice_Picture ||
        !self->m_picture)
        return;
    (void)XPicture_recordSetCompositionMode(
        self->m_picture, (int)self->m_state.m_compositionMode);
}

#if XPAINTER_RENDERHINT_ON
/* Qt QPicturePaintEngine::updateRenderHints() writes the complete hint mask
   as one PdcSetRenderHint record (qpaintengine_pic.cpp:274-281).  Recording
   the post-update mask, rather than an individual bit, also preserves the
   semantics of QPainter::setRenderHints(mask, on) when several bits change. */
static void painterRecord_renderHints(XPainter* self)
{
    if (!self || self->m_deviceKind != XPainterDevice_Picture ||
        !self->m_picture)
        return;
    (void)XPicture_recordSetRenderHints(self->m_picture,
                                        self->m_state.m_renderHints);
}
#endif /* XPAINTER_RENDERHINT_ON */

#if XPAINTER_BRUSH_ORIGIN_ON
/* Qt QPicturePaintEngine::updateBrushOrigin() writes one QPointF after a
   DirtyBrushOrigin update (qpaintengine_pic.cpp:194-202, 483-496).  The
   portable stream stores the same two coordinates as fixed-width floats,
   matching XPainterState and avoiding host-dependent QPointF padding. */
static void painterRecord_brushOrigin(XPainter* self)
{
    if (!self || self->m_deviceKind != XPainterDevice_Picture ||
        !self->m_picture)
        return;
    (void)XPicture_recordSetBrushOrigin(self->m_picture,
                                        self->m_state.m_brushOriginX,
                                        self->m_state.m_brushOriginY);
}
#endif /* XPAINTER_BRUSH_ORIGIN_ON */

/* Qt QPicturePaintEngine::updateMatrix() serializes the complete matrix
   after every DirtyTransform update (qpaintengine_pic.cpp:235-243 and
   :491).  Keep
   the world-matrix enable bit beside the matrix because XPainter stores the
   disabled matrix for worldTransform() queries while omitting it from the
   effective raster transform. */
static void painterRecord_transform(XPainter* self)
{
    bool enabled = true;
    if (!self || self->m_deviceKind != XPainterDevice_Picture ||
        !self->m_picture)
        return;
#if XPAINTER_WORLD_MATRIX_ON
    enabled = self->m_state.m_worldMatrixEnabled;
#endif /* XPAINTER_WORLD_MATRIX_ON */
    (void)XPicture_recordSetTransform(self->m_picture,
                                      &self->m_state.m_transform,
                                      enabled);
}

#if XPAINTER_VIEW_TRANSFORM_ON
/* Qt QPainter serializes window/viewport changes through DirtyTransform.
   Keep the two rectangles as separate fixed records because either setter
   may be called independently and the portable stream must preserve the
   corresponding query state as well as the effective mapping. */
static void painterRecord_window(XPainter* self)
{
    if (!self || self->m_deviceKind != XPainterDevice_Picture ||
        !self->m_picture)
        return;
    (void)XPicture_recordSetWindow(self->m_picture, &self->m_state.m_window);
}

static void painterRecord_viewport(XPainter* self)
{
    if (!self || self->m_deviceKind != XPainterDevice_Picture ||
        !self->m_picture)
        return;
    (void)XPicture_recordSetViewport(self->m_picture,
                                     &self->m_state.m_viewport);
}

static void painterRecord_viewTransformEnabled(XPainter* self)
{
    if (!self || self->m_deviceKind != XPainterDevice_Picture ||
        !self->m_picture)
        return;
    (void)XPicture_recordSetViewTransformEnabled(
        self->m_picture, self->m_state.m_viewTransformEnabled);
}
#endif /* XPAINTER_VIEW_TRANSFORM_ON */

#if XPAINTER_CLIP_ON
/* Qt QPicturePaintEngine 序列化裁剪状态时分别写入启用标志和裁剪区域
   （qpaintengine_pic.cpp:152-159、247-269）。回放期间直接调用同一
   XPainter setter，但 m_replaying 会抑制再次向 Picture 追加记录。 */
static void painterRecord_clipEnabled(XPainter* self)
{
    if (!self || self->m_replaying ||
        self->m_deviceKind != XPainterDevice_Picture || !self->m_picture)
        return;
    (void)XPicture_recordSetClipEnabled(self->m_picture,
                                        self->m_state.m_hasClip);
}

static void painterRecord_clipRect(XPainter* self, const XRect* rect,
                                   XPainterClipOperation operation)
{
    if (!self || self->m_replaying ||
        self->m_deviceKind != XPainterDevice_Picture || !self->m_picture)
        return;
    (void)XPicture_recordSetClipRect(self->m_picture, rect, (int)operation);
}

#if XPAINTER_CLIP_REGION_ON
static void painterRecord_clipRegion(XPainter* self, const XRegion* region,
                                     XPainterClipOperation operation)
{
    if (!self || self->m_replaying ||
        self->m_deviceKind != XPainterDevice_Picture || !self->m_picture)
        return;
    (void)XPicture_recordSetClipRegion(self->m_picture, region,
                                       (int)operation);
}
#endif /* XPAINTER_CLIP_REGION_ON */
#endif /* XPAINTER_CLIP_ON */

/* Qt QPicturePaintEngine::updateBackground() records PdcSetBkColor as a
   separate fixed-color command (qpaintengine_pic.cpp:219-231).  Keep this
   record independent of the optional background-brush feature so cropped
   builds still preserve QPainter::background(). */
static void painterRecord_backgroundColor(XPainter* self)
{
    if (!self || self->m_deviceKind != XPainterDevice_Picture ||
        !self->m_picture)
        return;
    (void)XPicture_recordSetBackgroundColor(self->m_picture,
                                            self->m_state.m_backgroundColor);
}

#if XPAINTER_BACKGROUND_ON
/* Qt writes PdcSetBkMode beside PdcSetBkColor.  The setter validates the
   two Qt modes before this recorder is reached, so the payload is fixed and
   replay validation remains deterministic. */
static void painterRecord_backgroundMode(XPainter* self)
{
    if (!self || self->m_deviceKind != XPainterDevice_Picture ||
        !self->m_picture)
        return;
    (void)XPicture_recordSetBackgroundMode(
        self->m_picture, (int)self->m_state.m_backgroundMode);
}
#endif /* XPAINTER_BACKGROUND_ON */

/* Qt updateBrush() writes PdcSetBrush whenever DirtyBrush changes.  The
   embedded record deliberately covers only the fixed style/color subset;
   variable gradient and texture payloads remain outside this opcode. */
static void painterRecord_brush(XPainter* self)
{
    int style = 0;
    if (!self || self->m_deviceKind != XPainterDevice_Picture ||
        !self->m_picture)
        return;
#if XPAINTER_BRUSH_ON
    style = (int)self->m_state.m_brush.m_style;
#endif /* XPAINTER_BRUSH_ON */
    (void)XPicture_recordSetBrush(self->m_picture, style,
                                  self->m_state.m_brushColor);
}

/* Qt updateBrush() carries the complete QBrush object.  The portable
   gradient opcode stores the embedded XPainterGradient subset so Picture
   replay retains geometry and stop colors without depending on QDataStream. */
#if XPAINTER_BRUSH_ON
static void painterRecord_brushGradient(XPainter* self)
{
    if (!self || self->m_deviceKind != XPainterDevice_Picture ||
        !self->m_picture)
        return;
    (void)XPicture_recordSetBrushGradient(
        self->m_picture, &self->m_state.m_brush.m_gradient);
}
#endif /* XPAINTER_BRUSH_ON */


/* ========== 画笔样式（虚线/点线） ========== */

void XPainter_setBackground(XPainter* self, uint32_t color)
{
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    self->m_state.m_backgroundColor = color;
#if XPAINTER_BACKGROUND_ON && XPAINTER_BRUSH_ON
    self->m_state.m_backgroundBrush.m_style = XPainterBrushStyle_SolidPattern;
    self->m_state.m_backgroundBrush.m_color = color;
    XMemset(&self->m_state.m_backgroundBrush.m_gradient, 0,
           sizeof(self->m_state.m_backgroundBrush.m_gradient));
#endif /* XPAINTER_BACKGROUND_ON && XPAINTER_BRUSH_ON */
    painterRecord_backgroundColor(self);
}

uint32_t XPainter_background(const XPainter* self)
{
    if (!self)
        return 0u;
    /* QPainter::background() on an inactive painter reads fakeState()->brush,
       whose default is NoBrush with opaque black color. */
    if (self->m_deviceKind == XPainterDevice_None)
        return 0xff000000u;
    return self->m_state.m_backgroundColor;
}
#if XPAINTER_BACKGROUND_ON
#if XPAINTER_BRUSH_ON
void XPainter_setBackground_2(XPainter* self, const XPainterBrush* brush)
{
    if (!self || self->m_deviceKind == XPainterDevice_None || !brush)
        return;
    self->m_state.m_backgroundBrush = *brush;
    self->m_state.m_backgroundColor = brush->m_color;
    painterRecord_backgroundColor(self);
}

void XPainter_backgroundBrush(const XPainter* self, XPainterBrush* out)
{
    if (!out)
        return;
    if (!self || self->m_deviceKind == XPainterDevice_None)
    {
        XMemset(out, 0, sizeof(*out));
        out->m_style = XPainterBrushStyle_NoBrush;
        /* Qt 的 fakeState() 使用 QBrush 默认值：NoBrush + 黑色。 */
        out->m_color = 0xff000000u;
        return;
    }
    *out = self->m_state.m_backgroundBrush;
}
#endif /* XPAINTER_BRUSH_ON */

void XPainter_setBackgroundMode(XPainter* self, XPainterBackgroundMode mode)
{
    if (!self || self->m_deviceKind == XPainterDevice_None)
        return;
    if (mode != XPainterBackgroundMode_Transparent &&
        mode != XPainterBackgroundMode_Opaque)
        return;
    if (self->m_state.m_backgroundMode == mode)
        return;
    self->m_state.m_backgroundMode = mode;
    painterRecord_backgroundMode(self);
}

XPainterBackgroundMode XPainter_backgroundMode(const XPainter* self)
{
    return (self && self->m_deviceKind != XPainterDevice_None)
                ? self->m_state.m_backgroundMode
                : XPainterBackgroundMode_Transparent;
}
#endif /* XPAINTER_BACKGROUND_ON */
#if XPAINTER_PENSTYLE_ON
/**
 * @brief      取某画笔样式的“画/空”二元相位模式。
 * @param style 画笔样式。
 * @param outPattern 输出模式表（画/空交替）。段长单位为笔宽倍数——
 *                   对标 Qt QPen：dash pattern 的每个数值都以 pen
 *                   width 为单位（qt_scale_dash_pattern 把节距乘以
 *                   笔宽），宽度变化时虚线视觉等比缩放（P2-B10）。
 * @param outCount 输出模式段数。
 * @return 实线样式返回 false（无需拆分）；NoPen 或无效样式也返回 false。
 */
static bool painterDashPattern(const XPainter* self,
                               const float** outPattern, int* outCount)
{
    /* 内置节距对标 Qt qpen.cpp 的风格化画笔默认表（DashLine {4,2}、
       DotLine {1,2}、DashDot {4,2,1,2}、DashDotDot {4,2,1,2,1,2}）；
       此前 DashLine 误为 {4,3}，画段同长而空段多 1（P1 复扫修正）。 */
    static const float kDash[2]      = { 4.0f, 2.0f };
    static const float kDot[2]       = { 1.0f, 2.0f };
    static const float kDashDot[4]   = { 4.0f, 2.0f, 1.0f, 2.0f };
    static const float kDashDotDot[6]= { 4.0f, 2.0f, 1.0f, 2.0f, 1.0f, 2.0f };
    XPainterPenStyle style;
    if (!self || !outPattern || !outCount) return false;
    style = self->m_state.m_penStyle;
    switch (style)
    {
        case XPainterPenStyle_DashLine:      *outPattern = kDash;      *outCount = 2; return true;
        case XPainterPenStyle_DotLine:       *outPattern = kDot;       *outCount = 2; return true;
        case XPainterPenStyle_DashDotLine:   *outPattern = kDashDot;   *outCount = 4; return true;
        case XPainterPenStyle_DashDotDotLine:*outPattern = kDashDotDot;*outCount = 6; return true;
        case XPainterPenStyle_CustomDashLine:
            /* 优先使用 QPen::setDashPattern 提供的动态数组。空节距回退
               实线：对标 Qt——QPen::setDashPattern 对空列表直接忽略
               （qpen.cpp：pattern 为空时不改变样式），且 QStroker 对
               空 dash pattern 按连续实线描边，视觉上等价 SolidLine
               （P2-B10：旧行为退化为 DashLine 节距，与 Qt 不符）。 */
            if (self->m_state.m_dashCount > 0) {
                *outPattern = self->m_state.m_dashPattern;
                *outCount = self->m_state.m_dashCount;
                return true;
            }
            return false;
        default:
            return false;
    }
}

/**
 * @brief      按当前画笔样式绘制一条线段。虚线/点线线段按二元模式拆成
 *             若干实线段后交由当前后端绘制；录制后端因此记录为实线段，
 *             XPicture_play 回放时强制实线，避免二次拆线。
 * @param self 绘制器指针。
 * @param x1/y1/x2/y2 线段端点。
 * @return 绘制成功返回 true。
 */
static bool painterDrawLineStyled(XPainter* self, int x1, int y1,
                                  int x2, int y2)
{
    const float* pat;
    int patCount;
    float dxf, dyf;
    float total;
    float pos;
    float unitScale;
    int idx;
    if (!self || !self->m_drawLine)
        return false;
    if (self->m_state.m_penStyle == XPainterPenStyle_NoPen)
        return true;
    if (!painterDashPattern(self, &pat, &patCount))
        return self->m_drawLine(self, x1, y1, x2, y2);
    /* 拆段产物均为实线段：临时置 Solid 让设备画线的 GPU 轴对齐快速
       路径逐段生效（DashLine 笔样式下每段都被拒入软件 Bresenham，
       成为图表次网格线这类场景最大的回退命令来源）。节距取表已在
       上方按原笔样式完成，置 Solid 不影响拆分口径；对软件路径无语义
       变化（设备画线本就逐段实线绘制）。 */
    {
        XPainterPenStyle savedStyle = self->m_state.m_penStyle;
        self->m_state.m_penStyle = XPainterPenStyle_SolidLine;
    /* 节距单位 = 笔宽倍数（对标 Qt qt_scale_dash_pattern：pattern 数值
       乘以 pen width）。笔宽 0 按 cosmetic 1px 处理，与设备线宽管线
       （painterRaster_drawLineDevice）一致。注意：节距沿用户坐标推进，
       不再乘世界变换缩放——与既有整型用户域拆段口径保持一致。 */
    unitScale = (float)(self->m_state.m_penWidth >= 1 ?
                        self->m_state.m_penWidth : 1);
    dxf = (float)(x2 - x1);
    dyf = (float)(y2 - y1);
    total = sqrtf(dxf * dxf + dyf * dyf);
    if (!(total > 0.0f) || !isfinite(total))
        return self->m_drawLine(self, x1, y1, x2, y2);
    /* 轴对齐虚线的整段批量绘制：每个虚线段单独走 m_drawLine 会重复
       做变换/裁剪/包围盒判定。图表次网格线（跨绘图区宽度、4px 节距）
       在最大化下每帧约 3400 次线段调用，是该页最大的单项开销。
       此处按节距一次性推进，只在端点做坐标映射。 */
    if ((dxf == 0.0f) != (dyf == 0.0f))
    {
        bool horizontal = (dyf == 0.0f);
        int from = horizontal ? x1 : y1;
        int to = horizontal ? x2 : y2;
        int fixed = horizontal ? y1 : x1;
        int step = (to >= from) ? 1 : -1;
        int span = (to >= from) ? (to - from) : (from - to);
        int consumed = 0;
        pos = 0.0f;
        idx = 0;
        while (consumed < span)
        {
            float segLen = pat[idx] * unitScale;
            int seg;
            bool draw = (idx & 1) == 0;
            if (segLen <= 0.0f) segLen = 1.0f;
            seg = painterRound(segLen);
            if (seg < 1) seg = 1;
            if (consumed + seg > span) seg = span - consumed;
            if (draw)
            {
                int a = from + step * consumed;
                int b = a + step * (seg > 0 ? seg : 1);
                bool ok = horizontal
                              ? self->m_drawLine(self, a, fixed, b, fixed)
                              : self->m_drawLine(self, fixed, a, fixed, b);
                if (!ok)
                {
                    self->m_state.m_penStyle = savedStyle;
                    return false;
                }
            }
            consumed += seg;
            idx = (idx + 1) % patCount;
        }
        self->m_state.m_penStyle = savedStyle;
        return true;
    }
    pos = 0.0f;
    idx = 0;
    while (pos < total)
    {
        float segLen = pat[idx] * unitScale;
        bool draw = (idx & 1) == 0;
        float t0, t1;
        if (segLen <= 0.0f) segLen = 1.0f;
        if (pos + segLen > total) segLen = total - pos;
        t0 = pos / total;
        t1 = (pos + segLen) / total;
        if (draw)
        {
            int aX = x1 + painterRound(dxf * t0);
            int aY = y1 + painterRound(dyf * t0);
            int bX = x1 + painterRound(dxf * t1);
            int bY = y1 + painterRound(dyf * t1);
            if (!self->m_drawLine(self, aX, aY, bX, bY))
            {
                self->m_state.m_penStyle = savedStyle;
                return false;
            }
        }
        pos += segLen;
        idx = (idx + 1) % patCount;
    }
    self->m_state.m_penStyle = savedStyle;
    return true;
    }
}
#endif /* XPAINTER_PENSTYLE_ON */


/* ========== 画刷渐变色工具 ========== */

#if XPAINTER_BRUSH_ON
/**
 * @brief      对 ARGB32 颜色做分量线性插值。
 * @param c0 起始颜色。
 * @param c1 结束颜色。
 * @param t  0.0~1.0 插值位置（越界自动钳位）。
 * @return 插值后的 ARGB32 颜色。
 */
static uint32_t painterLerpColor(uint32_t c0, uint32_t c1, float t)
{
    int r0, g0, b0, a0;
    int r1, g1, b1, a1;
    int r, g, b, a;
    if (t <= 0.0f) return c0;
    if (t >= 1.0f) return c1;
    r0 = (c0 >> 16) & 255; g0 = (c0 >> 8) & 255; b0 = c0 & 255; a0 = (c0 >> 24) & 255;
    r1 = (c1 >> 16) & 255; g1 = (c1 >> 8) & 255; b1 = c1 & 255; a1 = (c1 >> 24) & 255;
    r = r0 + (int)((r1 - r0) * t);
    g = g0 + (int)((g1 - g0) * t);
    b = b0 + (int)((b1 - b0) * t);
    a = a0 + (int)((a1 - a0) * t);
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    if (a < 0) a = 0; else if (a > 255) a = 255;
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) |
           ((uint32_t)g << 8) | (uint32_t)b;
}

/**
 * @brief      在用户坐标 x,y 处求渐变色颜色。
 * @param g 渐变色描述。
 * @param x 用户坐标 X。
 * @param y 用户坐标 Y。
 * @return ARGB32 颜色；无停止点时返回纯黑。
 */
/** @brief 按已求出的渐变参数 t（0~1）查停止点表取色。
 *  @details 与 painterGradientColor 的停止点查找/端点钳制语义一致，
 *           供按行预计算 t 的快速路径复用（避免逐像素重复几何求值）。 */
static uint32_t painterGradientColorAt(const XPainterGradient* g, float t)
{
    int i;
    if (!g) return 0xff000000u;
    if (!isfinite(t)) t = 0.0f;
    if (g->m_stopCount <= 0)
    {
        /* QGradient::stops() supplies implicit black-at-0/white-at-1
           stops when the caller has not configured any explicit stop. */
        return painterLerpColor(0xff000000u, 0xffffffffu,
                                t <= 0.0f ? 0.0f :
                                (t >= 1.0f ? 1.0f : t));
    }
    if (t <= 0.0f) return g->m_stops[0].m_color;
    if (t >= 1.0f) return g->m_stops[g->m_stopCount - 1].m_color;
    for (i = 0; i + 1 < g->m_stopCount; ++i)
    {
        const XPainterGradientStop* a = &g->m_stops[i];
        const XPainterGradientStop* b = &g->m_stops[i + 1];
        if (t <= b->m_position)
        {
            float span = b->m_position - a->m_position;
            float tt = span > 1.0e-6f ? (t - a->m_position) / span : 0.0f;
            return painterLerpColor(a->m_color, b->m_color, tt);
        }
    }
    return g->m_stops[g->m_stopCount - 1].m_color;
}

static uint32_t painterGradientColor(const XPainterGradient* g, float x, float y)
{
    float t;
    if (!g) return 0xff000000u;
    switch (g->m_type)
    {
        default:
        case XPainterGradientType_Linear:
        {
            float dx = g->m_endX - g->m_startX;
            float dy = g->m_endY - g->m_startY;
            float denom = dx * dx + dy * dy;
            if (denom > 1.0e-9f)
                t = ((x - g->m_startX) * dx + (y - g->m_startY) * dy) / denom;
            else
                t = 0.0f;
            break;
        }
        case XPainterGradientType_Radial:
        {
            float r = g->m_radius > 0.0f ? g->m_radius : 1.0f;
            float dx = x - g->m_centerX;
            float dy = y - g->m_centerY;
            t = sqrtf(dx * dx + dy * dy) / r;
            break;
        }
        case XPainterGradientType_Conical:
        {
            float dx = x - g->m_centerX;
            float dy = y - g->m_centerY;
            float a = atan2f(dy, dx) * 57.29577951308232f; /* 弧度转度 */
            a -= g->m_angleDeg;
            while (a < 0.0f) a += 360.0f;
            while (a >= 360.0f) a -= 360.0f;
            t = a / 360.0f;
            break;
        }
    }
    return painterGradientColorAt(g, t);
}
#endif /* XPAINTER_BRUSH_ON */

/* ========== 形状/多边形填充工具 ========== */

#if XPAINTER_POLYGON_ON || XPAINTER_SHAPE_ON || XPAINTER_PATH_ON
/** @brief 内部多边形顶点上限（椭圆采样与扫描填充共用）。 */
#define XPAINTER_POLY_MAX_POINTS 128
/** @brief 常见路径扁平化使用的栈内临时顶点容量。 */
#define XPAINTER_PATH_STACK_POINTS 96
typedef struct XPainterFillCrossing
{
    float m_x;
    int m_direction;
} XPainterFillCrossing;

/** @brief 路径复合填充使用的单个子路径视图。 */
typedef struct PainterPathFillContour
{
    float* m_xs;
    float* m_ys;
    int m_count;
    bool m_closed;
} PainterPathFillContour;

static bool painterGlyphContoursAlphaCoverage(
    const PainterPathFillContour* contours, int contourCount, float offsetX,
    float offsetY, uint8_t* alpha, int width, int height, int subdiv,
    XPainterFillRule fillRule);
static uint32_t painterGradientColorAt(const XPainterGradient* g, float t);

/* 渐变路径 GPU 快速路径：覆盖图光栅化 + 256 级 LUT → drawGradientAlpha
   （方向 B fillPath 原生化核心，设计详见 docs/xgui/architecture/架构与设计合订本.md#chapter-7）。
   [2026-10-18 裁剪守卫] 本函数引用 m_gpuActive/m_gpuBackend（结构体成员
   随 XPLATFORMINTEGRATION_ON && XGPU_ON 消失，XPainter.h:589-592），定义
   必须同守卫——桌面 GPU 构建（两开关恒 1）代码逐位不变；唯一调用点在
   XPAINTER_PATH_ON 分支内（无 GPU 构建本就裁空）。 */
#if XPLATFORMINTEGRATION_ON && XGPU_ON
static bool painterGpuFillPathGradient(
    XPainter* self, const PainterPathFillContour* contours,
    int contourCount, const XRect* bounds,
    const XPainterGradient* gradient, XPainterFillRule fillRule)
{
    unsigned char* coverage = NULL;
    unsigned char lutRgba[256 * 4];
    int lutAxis;
    int i;
    bool ok;
    float gx0, gy0, gx1, gy1;
    if (!self || !self->m_gpuActive || !self->m_gpuBackend || !contours ||
        contourCount <= 0 || !bounds || !gradient ||
        bounds->width <= 0 || bounds->height <= 0)
        return false;
    if (gradient->m_stopCount <= 0) return false;
    if (self->m_state.m_compositionMode != XPainterCompositionMode_Source &&
        self->m_state.m_compositionMode != XPainterCompositionMode_SourceOver)
        return false;
    if (painterGpuSyncRequested()) return false;
    gx0 = gradient->m_startX; gy0 = gradient->m_startY;
    gx1 = gradient->m_endX;   gy1 = gradient->m_endY;
    if (fabsf(gx0 - gx1) < 0.001f && fabsf(gy0 - gy1) >= 0.001f)
        lutAxis = 1;
    else if (fabsf(gy0 - gy1) < 0.001f && fabsf(gx0 - gx1) >= 0.001f)
        lutAxis = 0;
    else
        return false;
    {
        XImageTransform xform;
        float tx = 0.0f, ty = 0.0f;
        if (!painterEffectiveTransform(&self->m_state, &xform))
            return false;
        if (painterMatrixIsIdentity(&xform))
        { tx = 0.0f; ty = 0.0f; }
        else if (!painterMatrixTranslation(&xform, &tx, &ty))
            return false;
        /* 构建覆盖图。 */
        coverage = (unsigned char*)XMalloc_System((size_t)bounds->width *
                                                  (size_t)bounds->height);
        if (!coverage) return false;
        XMemset(coverage, 0,
                (size_t)bounds->width * (size_t)bounds->height);
        if (!painterGlyphContoursAlphaCoverage(
                contours, contourCount,
                -(float)bounds->x, -(float)bounds->y,
                coverage, bounds->width, bounds->height,
                4, fillRule))
        {
            XFree_System(coverage);
            return false;
        }
        /* 构建 256 级预乘 LUT。 */
        for (i = 0; i < 256; ++i)
        {
            uint32_t c = painterGradientColorAt(gradient,
                                                (float)i / 255.0f);
            /* 预乘：管线预期 premul ARGB32（对标 XImage_setPixel 到
               ARGB32_Premultiplied 的内部转换）。 */
            {
                unsigned int pa = (c >> 24) & 0xffu;
                unsigned int pr = (((c >> 16) & 0xffu) * pa + 127) / 255;
                unsigned int pg = (((c >> 8) & 0xffu) * pa + 127) / 255;
                unsigned int pb = ((c & 0xffu) * pa + 127) / 255;
                lutRgba[i * 4 + 0] = (unsigned char)pb;
                lutRgba[i * 4 + 1] = (unsigned char)pg;
                lutRgba[i * 4 + 2] = (unsigned char)pr;
                lutRgba[i * 4 + 3] = (unsigned char)pa;
            }
        }
        painterGpuBatchFlush();
#if XPAINTER_CLIP_ON
        if (self->m_state.m_hasClip)
            XGpuRenderBackend_setClipRect(self->m_gpuBackend,
                                          &self->m_state.m_clipRect);
        else
            XGpuRenderBackend_setClipRect(self->m_gpuBackend, NULL);
#endif
        ok = XGpuRenderBackend_drawGradientAlpha(
            self->m_gpuBackend, coverage, bounds->width, bounds->height,
            bounds->x + (int)tx, bounds->y + (int)ty,
            lutRgba, lutAxis, self->m_state.m_opacity,
            self->m_state.m_compositionMode ==
                XPainterCompositionMode_SourceOver);
        XFree_System(coverage);
        return ok;
    }
}
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */

static int painter8x16FloorInt(float value);
static int painter8x16CeilInt(float value);
static bool painterGlyphContoursAlphaCoverage(
    const PainterPathFillContour* contours, int contourCount, float offsetX,
    float offsetY, uint8_t* alpha, int width, int height, int subdiv,
    XPainterFillRule fillRule);
static bool painterFillContoursAntialiased(XPainter* self,
    const PainterPathFillContour* contours, int contourCount,
    XPainterFillRule fillRule, uint32_t brushColor, int subdiv);
static bool painterFillPolygonShape(XPainter* self, int n,
                                    const float* uxs, const float* uys,
                                    XPainterFillRule fillRule);
/* 路径填充（定义在路径章节）：GPU 画布重入回调需前置声明。 */
static bool painterFillPathContours(XPainter* self,
                                    const PainterPathFillContour* contours,
                                    int contourCount,
                                    XPainterFillRule fillRule);
/* 路径填充规则 getter（定义在路径章节；掩码重建在此之前取用）。
   XPainterPath 类型随 XPAINTER_PATH_ON 声明，前置声明须同守卫。 */
#if XPAINTER_PATH_ON
XPainterFillRule XPainterPath_fillRule(const XPainterPath* self);
#endif /* XPAINTER_PATH_ON */

/** @brief 渐变多边形局部提交的命令参数（用户坐标顶点）。 */
typedef struct PainterGpuPolyArgs
{
    int m_n;                        /**< 顶点数（>=3）。 */
    const float* m_uxs;             /**< 顶点 X 数组（借用，重入期间有效）。 */
    const float* m_uys;             /**< 顶点 Y 数组（借用）。 */
    XPainterFillRule m_fillRule;    /**< 填充规则。 */
} PainterGpuPolyArgs;

/** @brief 渐变多边形局部提交回调：重入软件实现。 */
static void painterGpuPolyCommand(XPainter* self, void* userData)
{
    const PainterGpuPolyArgs* args = (const PainterGpuPolyArgs*)userData;
    painterFillPolygonShape(self, args->m_n, args->m_uxs, args->m_uys,
                            args->m_fillRule);
}

/** @brief 轮廓填充局部提交的命令参数（轮廓借用，重入期间有效）。
 *  @note 与后方 drawPath 的 PainterGpuPathArgs（整条 XPainterPath）区分：
 *        本结构只为「已展平的轮廓数组」服务，供非 AA 设备扫描线
 *        在 GPU 会话下走批画布。 */
typedef struct PainterGpuFillContoursArgs
{
    const PainterPathFillContour* m_contours; /**< 轮廓数组（借用）。 */
    int m_contourCount;                       /**< 轮廓数。 */
    XPainterFillRule m_fillRule;              /**< 填充规则。 */
} PainterGpuFillContoursArgs;

/** @brief 轮廓填充局部提交回调：重入软件实现（m_gpuActive 已关闭）。 */
static void painterGpuFillContoursCommand(XPainter* self, void* userData)
{
    const PainterGpuFillContoursArgs* args =
        (const PainterGpuFillContoursArgs*)userData;
    painterFillPathContours(self, args->m_contours, args->m_contourCount,
                            args->m_fillRule);
}

/** @brief 按填充规则把排序后的交点转换为成对填充区间。 */
static int painterBuildFillSpans(XPainterFillCrossing* crossings, int count,
                                 XPainterFillRule rule, float* spans)
{
    int i;
    int spanCount = 0;
    if (!crossings || !spans || count <= 0) return 0;
    if (rule != XPainterFillRule_Winding)
    {
        for (i = 0; i + 1 < count; i += 2)
        {
            spans[spanCount++] = crossings[i].m_x;
            spans[spanCount++] = crossings[i + 1].m_x;
        }
        return spanCount;
    }
    {
        int winding = 0;
        float start = 0.0f;
        for (i = 0; i < count; ++i)
        {
            float x = crossings[i].m_x;
            int previous = winding;
            winding += crossings[i].m_direction;
            if (previous == 0 && winding != 0)
                start = x;
            else if (previous != 0 && winding == 0)
            {
                spans[spanCount++] = start;
                spans[spanCount++] = x;
            }
        }
    }
    return spanCount;
}

/**
 * @brief      对多边形做用户坐标扫描线填充（支持实心与渐变色近似）。
 *             - 实心：逐行调用公开 fillRect，编码器/播放器都能正确变换；
 *             - 渐变色：录制/回放路径按每行左端点取色近似（文档注明）。
 * @param self 绘制器指针。
 * @param n    顶点数。
 * @param uxs  顶点 X 数组。
 * @param uys  顶点 Y 数组。
 * @param color 实心填充色（渐变色路径忽略到 GHOST）。
 * @param gradient 是否按渐变色逐点取色（仅对录制路径近似）。
 */
static bool painterScanFillUser(XPainter* self, int n,
                                const float* uxs, const float* uys,
                                uint32_t color, bool gradient,
                                XPainterFillRule fillRule)
{
    XPainterFillCrossing* crossings;
    float* spans;
    float minY, maxY;
    int y0, y1, py;
    int i;
    void* heapStorage = NULL;
    size_t crossingBytes;
    size_t spanBytes;
    size_t storageBytes;
    if (!self || !uxs || !uys || n < 3) return self != NULL;
    if ((size_t)n > ((size_t)-1) / sizeof(*crossings) ||
        (size_t)n > ((size_t)-1) / sizeof(*spans))
        return false;
    crossingBytes = (size_t)n * sizeof(*crossings);
    spanBytes = (size_t)n * sizeof(*spans);
    if (crossingBytes > ((size_t)-1) - spanBytes) return false;
    storageBytes = crossingBytes + spanBytes;
    /* 交点数量随调用方顶点数增长，不能把固定容量数组放在栈上；
       交点和跨度共用一次 Hybrid 分配，减少分配次数。 */
    heapStorage = XMalloc_Hybrid(storageBytes);
    if (!heapStorage) return false;
    crossings = (XPainterFillCrossing*)heapStorage;
    spans = (float*)((unsigned char*)heapStorage + crossingBytes);
    minY = maxY = uys[0];
    for (i = 1; i < n; ++i)
    {
        if (uys[i] < minY) minY = uys[i];
        if (uys[i] > maxY) maxY = uys[i];
    }
    if (!painterSpanPixelRange(minY, maxY, &y0, &y1))
    {
        if (heapStorage)
            XFree_Hybrid(heapStorage);
        return true;
    }
    for (py = y0; py <= y1; ++py)
    {
        float yc = (float)py + 0.5f;
        int xc = 0;
        int j;
        for (j = 0; j < n; ++j)
        {
            int k = (j + 1) % n;
            float ay = uys[j], by = uys[k];
            if ((ay <= yc && by > yc) || (by <= yc && ay > yc))
            {
                float t = (yc - ay) / (by - ay);
                crossings[xc].m_x = uxs[j] + t * (uxs[k] - uxs[j]);
                crossings[xc].m_direction = by > ay ? 1 : -1;
                ++xc;
            }
        }
        if (xc >= 2)
        {
            /* 简单插入排序 */
            {
                int a, b;
                for (a = 1; a < xc; ++a)
                {
                    XPainterFillCrossing key = crossings[a];
                    b = a - 1;
                    while (b >= 0 && crossings[b].m_x > key.m_x)
                    { crossings[b + 1] = crossings[b]; --b; }
                    crossings[b + 1] = key;
                }
            }
            {
                int spanCount = painterBuildFillSpans(crossings, xc,
                                                       fillRule, spans);
                for (j = 0; j + 1 < spanCount; j += 2)
                {
                    float left = spans[j];
                    float right = spans[j + 1];
                    int xl;
                    int xr;
                    if (painterSpanPixelRange(left, right, &xl, &xr))
                    {
                        XRect r;
                        uint32_t fc = color;
                        if (gradient)
                        {
#if XPAINTER_BRUSH_ON
                            const XPainterGradient* g = &self->m_state.m_brush.m_gradient;
                            fc = painterGradientColor(
                                    g,
                                    (float)(xl + xr) * 0.5f -
#if XPAINTER_BRUSH_ORIGIN_ON
                                        self->m_state.m_brushOriginX,
#else
                                        0.0f,
#endif
                                    (float)py -
#if XPAINTER_BRUSH_ORIGIN_ON
                                        self->m_state.m_brushOriginY);
#else
                                        0.0f);
#endif
#endif /* XPAINTER_BRUSH_ON */
                        }
                        r.x = xl; r.y = py; r.width = xr - xl + 1; r.height = 1;
                        if (!XPainter_fillRect(self, &r, fc))
                        {
                            if (heapStorage) XFree_Hybrid(heapStorage);
                            return false;
                        }
                    }
                }
            }
        }
    }
    if (heapStorage) XFree_Hybrid(heapStorage);
    return true;
}

/** @brief XGPU_POLY_FILL_CANVAS 环境开关（缺省=开；"0"=回退直写）。
 *  @details GPU 会话实心多边形/椭圆填充路由：开（默认）=批量画布重入
 *           （painterGpuSubmitSoftwareCommandRect，与 SW 同一扫描线光栅
 *           算法，逐位一致且经画布脏区提交上屏）；关=旧「ApplyStateClip
 *           + 跨距直写 m_image」行为——注意 GPU 会话下帧内容在 FBO，
 *           跨距直写（XImage_fillRect/fastBlend/putPixel）不经驱动入口
 *           必然丢失（面积多边形填充消失、离散点空心圆环的根因），仅
 *           留作 SW 侧诊断对照，不得在 GPU 会话使用。 */
static bool xgpu_poly_fill_canvas_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_POLY_FILL_CANVAS");
        requested = !(value && *value && value[0] == '0' && value[1] == 0);
    }
    return requested != 0;
}

/** @brief 实心跨距直上 GPU 的开关（XGPU_SPAN_GPU=0 回退软件画布路径）。
 *  @details 默认开：「全部 GPU」的实心扫描填充通道——扫描线跨距压成
 *           1px 高矩形批，由驱动一次提交（GL 走既有 quad 合批、VK 走
 *           三角形列表管线），不再逐像素写 CPU 画布再整块上传。
 *           跨距像素范围与软件扫描线同源（painterSpanPixelRange），
 *           逐位一致；驱动拒绝（容量不足等）时自动回退旧路径。 */
static bool xgpu_span_gpu_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_SPAN_GPU");
        requested = !(value && *value && value[0] == '0' && value[1] == 0);
    }
    return requested != 0;
}

/**
 * @brief      多子路径的 GPU 扫描填充：跨距 → 1px 矩形批一次提交。
 * @details    与软件扫描线逐行同算法（yc=py+0.5、HalfOpen 交叉、同一
 *             fillRule/排序/painterSpanPixelRange），只是把每个跨距写成
 *             一个矩形而不是逐像素写入，因此像素范围逐位一致。
 *             多子路径按各自闭合环独立求交（孔洞 = 反向环，与
 *             painterFillPathContours 的软件扫描同口径）。
 *             支持形态：实色、行常量垂直线性渐变、非图案、
 *             Source/SourceOver。其余形态由调用方回退旧路径。
 *             单条折线（drawPolygon）经下方 painterGpuSpanFill 包装调用。
 * @return     true 已由驱动提交（含「无像素可填」）；false 未提交。
 */
static bool painterGpuSpanFillContours(XPainter* self,
                                       const PainterPathFillContour* contours,
                                       int contourCount,
                                       XPainterFillRule fillRule,
                                       const XImageTransform* inverse,
                                       bool rowConstGradient,
                                       uint32_t solidColor, bool sourceOver)
{
    XPainterFillCrossing* crossings;
    float* spans;
    XRect* rects = NULL;
    uint32_t* colors = NULL;
    int rectCap = 0;
    int rectCount = 0;
    float minX, maxX, minY, maxY;
    int px0, px1, py0, py1;
    size_t total = 0;
    int ci;
    int py;
    bool ok = false;
    int width;
    int height;
    if (!self || !self->m_gpuActive || !self->m_gpuBackend || !contours ||
        contourCount <= 0)
        return false;
    if (painterPatternActive(self)) return false;
    width = XGpuRenderBackend_width(self->m_gpuBackend);
    height = XGpuRenderBackend_height(self->m_gpuBackend);
    if (width <= 0 || height <= 0) return false;
    minX = 1.0e9f;
    maxX = -1.0e9f;
    minY = 1.0e9f;
    maxY = -1.0e9f;
    for (ci = 0; ci < contourCount; ++ci)
    {
        const PainterPathFillContour* ct = &contours[ci];
        int i;
        if (!ct->m_xs || !ct->m_ys || ct->m_count < 2) continue;
        total += (size_t)ct->m_count;
        for (i = 0; i < ct->m_count; ++i)
        {
            if (ct->m_xs[i] < minX) minX = ct->m_xs[i];
            if (ct->m_xs[i] > maxX) maxX = ct->m_xs[i];
            if (ct->m_ys[i] < minY) minY = ct->m_ys[i];
            if (ct->m_ys[i] > maxY) maxY = ct->m_ys[i];
        }
    }
    if (total < 3) return false;
    if (!painterSpanPixelRange(minY, maxY, &py0, &py1) ||
        !painterSpanPixelRange(minX, maxX, &px0, &px1))
        return true; /* 无像素：等价填充成功 */
    if (py0 < 0) py0 = 0;
    if (px0 < 0) px0 = 0;
    if (py1 >= height) py1 = height - 1;
    if (px1 >= width) px1 = width - 1;
    if (py0 > py1 || px0 > px1) return true;
    crossings = (XPainterFillCrossing*)XMalloc_System(
        total * sizeof(*crossings));
    spans = (float*)XMalloc_System(total * sizeof(*spans));
    if (!crossings || !spans) goto done;
    rectCap = (py1 - py0 + 1) * 2;
    if (rectCap < 8) rectCap = 8;
    rects = (XRect*)XMalloc_System((size_t)rectCap * sizeof(*rects));
    colors = (uint32_t*)XMalloc_System((size_t)rectCap * sizeof(*colors));
    if (!rects || !colors) goto done;
    for (py = py0; py <= py1; ++py)
    {
        float yc = (float)py + 0.5f;
        int xc = 0;
        int j;
        int spanCount;
        uint32_t rowColor = solidColor;
        if (rowConstGradient && inverse)
        {
            /* 与软件行常量渐变同款：整行 t 恒定，按行首像素逆映射求 t。 */
            const XPainterGradient* g = &self->m_state.m_brush.m_gradient;
            float ux;
            float uy;
            float t;
            if (!painterMapPoint(inverse, (float)px0 + 0.5f, yc, &ux, &uy))
                continue;
#if XPAINTER_BRUSH_ORIGIN_ON
            uy -= self->m_state.m_brushOriginY;
#endif
            {
                float dy = g->m_endY - g->m_startY;
                t = fabsf(dy) > 1.0e-9f ? (uy - g->m_startY) / dy : 0.0f;
            }
            if (!isfinite(t)) t = 0.0f;
            rowColor = painterGradientColorAt(g, t);
            rowColor = painterApplyOpacity(rowColor, self->m_state.m_opacity);
        }
        for (ci = 0; ci < contourCount; ++ci)
        {
            const PainterPathFillContour* ct = &contours[ci];
            if (!ct->m_xs || !ct->m_ys || ct->m_count < 2) continue;
            for (j = 0; j < ct->m_count; ++j)
            {
                int k = (j + 1) % ct->m_count;
                float ay = ct->m_ys[j];
                float by = ct->m_ys[k];
                if ((ay <= yc && by > yc) || (by <= yc && ay > yc))
                {
                    float t = (yc - ay) / (by - ay);
                    crossings[xc].m_x = ct->m_xs[j] +
                                        t * (ct->m_xs[k] - ct->m_xs[j]);
                    crossings[xc].m_direction = by > ay ? 1 : -1;
                    ++xc;
                }
            }
        }
        if (xc < 2) continue;
        for (j = 1; j < xc; ++j)
        {
            XPainterFillCrossing key = crossings[j];
            int k = j - 1;
            while (k >= 0 && crossings[k].m_x > key.m_x)
            {
                crossings[k + 1] = crossings[k];
                --k;
            }
            crossings[k + 1] = key;
        }
        spanCount = painterBuildFillSpans(crossings, xc, fillRule, spans);
        for (j = 0; j + 1 < spanCount; j += 2)
        {
            int xl;
            int xr;
            if (!painterSpanPixelRange(spans[j], spans[j + 1], &xl, &xr))
                continue;
            if (xl < px0) xl = px0;
            if (xr > px1) xr = px1;
            if (xl > xr) continue;
            if (rectCount >= rectCap)
            {
                int newCap = rectCap * 2;
                XRect* grown = (XRect*)XRealloc_System(
                    rects, (size_t)newCap * sizeof(*rects));
                uint32_t* grownColors;
                if (!grown) goto done;
                rects = grown;
                grownColors = (uint32_t*)XRealloc_System(
                    colors, (size_t)newCap * sizeof(*colors));
                if (!grownColors) goto done;
                colors = grownColors;
                rectCap = newCap;
            }
            rects[rectCount].x = xl;
            rects[rectCount].y = py;
            rects[rectCount].width = xr - xl + 1;
            rects[rectCount].height = 1;
            colors[rectCount] = rowColor;
            ++rectCount;
        }
    }
    if (rectCount == 0)
    {
        ok = true; /* 无像素：等价填充成功 */
        goto done;
    }
    if (!painterGpuApplyStateClip(self)) goto done;
    ok = XGpuRenderBackend_drawRectBatch(self->m_gpuBackend, rects, colors,
                                         rectCount, solidColor, sourceOver);

done:
    if (colors) XFree_System(colors);
    if (rects) XFree_System(rects);
    if (spans) XFree_System(spans);
    if (crossings) XFree_System(crossings);
    return ok;
}

/** @brief 单条闭合折线的 GPU 跨距批（drawPolygon 入口的既有形态包装）。 */
static bool painterGpuSpanFill(XPainter* self, const float* dtx,
                               const float* dty, int n,
                               XPainterFillRule fillRule,
                               const XImageTransform* inverse,
                               bool rowConstGradient, uint32_t solidColor,
                               bool sourceOver)
{
    PainterPathFillContour contour;
    if (!dtx || !dty || n < 3) return false;
    contour.m_xs = (float*)dtx;
    contour.m_ys = (float*)dty;
    contour.m_count = n;
    contour.m_closed = true;
    return painterGpuSpanFillContours(self, &contour, 1, fillRule, inverse,
                                      rowConstGradient, solidColor, sourceOver);
}

/**
 * @brief      设备空间扫描填充（软件光栅后端；逐像素支持渐变色）。
 * @param self 绘制器指针（必须绑定图像）。
 * @param n    顶点数。
 * @param uxs  用户坐标顶点 X。
 * @param uys  用户坐标顶点 Y。
 * @param color 实心填充色。
 * @param gradient 是否按渐变色逐点取色。
 */
static bool painterScanFillDevice(XPainter* self, int n,
                                  const float* uxs, const float* uys,
                                  uint32_t color, bool gradient,
                                  XPainterFillRule fillRule)
{
    XImageTransform transform;
    float* dtx;
    float* dty;
    XPainterFillCrossing* crossings;
    float* spans;
    float minX, maxX, minY, maxY;
    int px0, px1, py0, py1;
    int py;
    int i;
    XImageTransform inverse;
    bool haveInverse = false;
    uint32_t solidColor = 0u;
    bool bulkSolid = false;
    void* heapStorage = NULL;
    size_t dtxBytes;
    size_t dtyBytes;
    size_t crossingBytes;
    size_t spanBytes;
    size_t storageBytes;
    if (!self || !self->m_image || !uxs || !uys || n < 3)
        return self != NULL;
    if ((size_t)n > ((size_t)-1) / sizeof(*dtx) ||
        (size_t)n > ((size_t)-1) / sizeof(*crossings))
        return false;
    dtxBytes = (size_t)n * sizeof(*dtx);
    dtyBytes = (size_t)n * sizeof(*dty);
    crossingBytes = (size_t)n * sizeof(*crossings);
    spanBytes = (size_t)n * sizeof(*spans);
    if (dtxBytes > ((size_t)-1) - dtyBytes) return false;
    storageBytes = dtxBytes + dtyBytes;
    if (storageBytes > ((size_t)-1) - crossingBytes) return false;
    storageBytes += crossingBytes;
    if (storageBytes > ((size_t)-1) - spanBytes) return false;
    storageBytes += spanBytes;
    /* 设备空间的四组临时数组也放入同一 Hybrid 块，避免绘制线程栈
       随多边形复杂度增长。 */
    heapStorage = XMalloc_Hybrid(storageBytes);
    if (!heapStorage) return false;
    dtx = (float*)heapStorage;
    dty = dtx + n;
    crossings = (XPainterFillCrossing*)(dty + n);
    spans = (float*)(crossings + n);
    if (!painterEffectiveTransform(&self->m_state, &transform))
        goto fail;
    for (i = 0; i < n; ++i)
    {
        float a, b;
        if (!painterMapPoint(&transform, uxs[i], uys[i], &a, &b))
            goto fail;
        dtx[i] = a; dty[i] = b;
    }
    minX = maxX = dtx[0];
    minY = maxY = dty[0];
    for (i = 1; i < n; ++i)
    {
        if (dtx[i] < minX) minX = dtx[i];
        if (dtx[i] > maxX) maxX = dtx[i];
        if (dty[i] < minY) minY = dty[i];
        if (dty[i] > maxY) maxY = dty[i];
    }
#if XPAINTER_PATH_ON
    /* AA 提示开启时：设备坐标顶点已就绪，走灰度覆盖图路径——软件经
       putPixel 混合（含裁剪）。GPU 会话实心多边形改走下方扫描线跨距
       → fillRect（GL 原语）：覆盖光栅器子采样约定（yc=py、行范围
       minY-0.5..maxY+0.5、HalfOpen 跨距）与 SW 扫描线（yc=py+0.5、
       painterSpanPixelRange）差 ±0.5px，是撕裂协议斜边每行 ±1 整像
       素差异的根因（night4 v3 协议口径实测 110 格全部集中在面积多边
       形斜边与底行）；跨距→fillRect 与软件逐位同像素（撕裂协议调和
       2026-09-28，裁决 A）。 */
    if (!gradient)
    {
        bool antialias = false;
#if XPAINTER_RENDERHINT_ON
        antialias = (self->m_state.m_renderHints &
                     XPainterRenderHint_Antialiasing) != 0u;
#endif /* XPAINTER_RENDERHINT_ON */
        if (antialias)
        {
            /* 覆盖光栅器已支持 fillRule（此前恒 OddEven，Winding 交叉区
               出孔洞，GPU 非 AA Winding 不得不绕道 painterGpuPolyCommand
               软件局部提交——根因修复后该特例路径冗余，删除并统一走
               覆盖图提交）。 */
            PainterPathFillContour contour;
            bool filled;
            contour.m_xs = dtx;
            contour.m_ys = dty;
            contour.m_count = n;
            contour.m_closed = true;
            filled = painterFillContoursAntialiased(
                self, &contour, 1, fillRule, color, 4);
            XFree_Hybrid(heapStorage);
            return filled;
        }
    }
#endif /* XPAINTER_PATH_ON */
#if XPAINTER_PATH_ON
    /* 渐变笔刷无 GPU 快速路径：软件光栅（逐像素取色）局部提交，
       不整帧降级。 */
    if (gradient && self->m_gpuActive)
    {
        PainterGpuPolyArgs args;
        bool filled;
        args.m_n = n;
        args.m_uxs = uxs;
        args.m_uys = uys;
        args.m_fillRule = fillRule;
        if (xpainter_prof_requested())
            ++g_xpainterProf.m_bdPoly;
        filled = painterGpuSubmitSoftwareCommand(self, painterGpuPolyCommand,
                                                 &args);
        XFree_Hybrid(heapStorage);
        return filled;
    }
#endif /* XPAINTER_PATH_ON */
    if (self->m_gpuActive)
    {
        /* [全部 GPU M1/M3 2026-11-22] 扫描填充直上 GPU：跨距压成 1px 高
           矩形批，驱动一次提交（VK 三角形列表 / GL quad 合批），替代下方
           「CPU 逐像素写暂存画布 → 整块上传」。跨距算法与软件同源，像素
           逐位一致；实色之外还支持**垂直线性渐变**（行常量口径：整行 t
           恒定，按行首逆映射求色，与软件行常量路径逐位一致）。其他渐变
           形态/图案/合成模式回退旧路径。 */
        if (xgpu_span_gpu_requested() &&
            (self->m_state.m_compositionMode ==
                 XPainterCompositionMode_SourceOver ||
             self->m_state.m_compositionMode == XPainterCompositionMode_Source))
        {
            XImageTransform spanInverse;
            bool rowConstGradient = false;
            bool spanOk;
            if (gradient)
            {
                const XPainterGradient* g =
                    &self->m_state.m_brush.m_gradient;
                if (g->m_type == XPainterGradientType_Linear &&
                    fabsf(g->m_endY - g->m_startY) > 1.0e-9f &&
                    fabsf(g->m_startX - g->m_endX) <= 1.0e-6f &&
                    !painterPatternActive(self) &&
                    painterMatrixInvert(&transform, &spanInverse) &&
                    fabsf(spanInverse.m12) < 1.0e-6f &&
                    fabsf(spanInverse.m13) < 1.0e-6f)
                    rowConstGradient = true;
                if (!rowConstGradient)
                    goto span_fill_skip;
            }
            spanOk = painterGpuSpanFill(
                self, dtx, dty, n, fillRule,
                rowConstGradient ? &spanInverse : NULL, rowConstGradient,
                gradient ? 0u : painterApplyOpacity(color,
                                                    self->m_state.m_opacity),
                self->m_state.m_compositionMode ==
                    XPainterCompositionMode_SourceOver);
            if (spanOk)
            {
                XFree_Hybrid(heapStorage);
                return true;
            }
        }
    span_fill_skip:
        /* GPU 会话实心多边形：批量画布重入（默认）——重入关闭 m_gpuActive
           后经同一扫描线算法直写透明暂存画布（与 SW 逐位一致），冲批经
           drawImageRegion 脏区提交上屏；脏区=多边形设备 bbox。修复旧路
           径「跨距直写 m_image」在 GPU 会话全部丢失（帧内容在 FBO，直
           写不进 FBO）：面积多边形填充消失、离散点空心圆环的根因。
           XGPU_POLY_FILL_CANVAS=0 回退直写旧行为（GPU 会话会丢填充，
           仅 SW 侧诊断对照）。 */
        if (xgpu_poly_fill_canvas_requested())
        {
            PainterGpuPolyArgs args;
            XRect polyRect;
            bool filled;
            args.m_n = n;
            args.m_uxs = uxs;
            args.m_uys = uys;
            args.m_fillRule = fillRule;
            polyRect.x = (int)minX;
            polyRect.y = (int)minY;
            polyRect.width = (int)(maxX - minX) + 1;
            polyRect.height = (int)(maxY - minY) + 1;
            filled = painterGpuSubmitSoftwareCommandRect(
                self, painterGpuPolyCommand, &args, &polyRect);
            /* [P2-3 GPU 唯一渲染器 2026-11-22] 不再每填充立即冲批：批画布
               跨多个多边形/路径存续，由后续原语的冲批点（fillRect /
               drawImage / 设裁剪 / 字形 / XGui painter end / 呈现链）按
               顺序统一落盘。顺序正确性依据：所有会在其上叠画的 GPU 原语
               入口都先 painterGpuBatchFlush（见各原语注释），批内像素
               先于后续原语进入 FBO；XPainter_end 亦冲批，故帧末/上屏
               不会漏内容。
               旧口径（每填充一次 bbox 上传）在多边形密集页是主要上传
               成本；XGPU_POLY_FILL_CANVAS=0 仍保留直写诊断回退。 */
            XFree_Hybrid(heapStorage);
            return filled;
        }
        /* 回退路径（XGPU_POLY_FILL_CANVAS=0）：ApplyStateClip + 跨距直
           写（GPU 会话丢填充，见上）。 */
        if (!painterGpuApplyStateClip(self))
        {
            PainterGpuPolyArgs args;
            bool filled;
            args.m_n = n;
            args.m_uxs = uxs;
            args.m_uys = uys;
            args.m_fillRule = fillRule;
            filled = painterGpuSubmitSoftwareCommand(self,
                                                     painterGpuPolyCommand,
                                                     &args);
            XFree_Hybrid(heapStorage);
            return filled;
        }
    }
    else
        XPAINTER_GPU_FALLBACK(self);
    if (!painterSpanPixelRange(minX, maxX, &px0, &px1) ||
        !painterSpanPixelRange(minY, maxY, &py0, &py1))
        goto done;
    if (px0 < 0) px0 = 0;
    if (py0 < 0) py0 = 0;
    if (px1 >= XImage_width(self->m_image)) px1 = XImage_width(self->m_image) - 1;
    if (py1 >= XImage_height(self->m_image)) py1 = XImage_height(self->m_image) - 1;
    if (gradient)
        haveInverse = painterMatrixInvert(&transform, &inverse);
    /* 行常量渐变检测：轴对齐（无旋转/缩放，仅平移）变换下的垂直线性
       渐变，t 在整行内恒定。图表背景/绘图区背景正是这种形态，最大化
       时约 300 万像素/帧；逐像素做矩阵求逆 + 停止点查找是该页 32ms/帧
       的主因。此处改为每行求值一次，行内整段按纯色填充（与逐像素结果
       逐位一致：同一 t 值 → 同一颜色）。 */
    {
        bool rowConst = false;
        uint32_t rowColor = 0;
        /* 条件：垂直线性渐变 + 逆变换中 uy 与 px 无关。
           inverse 形如 [i11 i21 idx; i12 i22 idy; i13 i23 i33]，
           uy = (i12*px + i22*py + idy) / (i13*px + i23*py + i33)，
           故要求 i12 == 0 且 i13 == 0（无旋转/错切/透视）。 */
        if (gradient && haveInverse &&
            self->m_state.m_brush.m_gradient.m_type ==
                XPainterGradientType_Linear &&
            self->m_state.m_brush.m_gradient.m_startX ==
                self->m_state.m_brush.m_gradient.m_endX &&
            fabsf(inverse.m12) < 1.0e-6f &&
            fabsf(inverse.m13) < 1.0e-6f &&
            !painterPatternActive(self))
            rowConst = true;
        if (rowConst)
        {
            const XPainterGradient* g = &self->m_state.m_brush.m_gradient;
            float dy = g->m_endY - g->m_startY;
            for (py = py0; py <= py1; ++py)
            {
                float yc = (float)py + 0.5f;
                float ux;
                float uy;
                float t;
                int xc = 0;
                int j;
                for (j = 0; j < n; ++j)
                {
                    int k = (j + 1) % n;
                    float ay = dty[j], by = dty[k];
                    if ((ay <= yc && by > yc) || (by <= yc && ay > yc))
                    {
                        float tt = (yc - ay) / (by - ay);
                        crossings[xc].m_x = dtx[j] + tt * (dtx[k] - dtx[j]);
                        crossings[xc].m_direction = by > ay ? 1 : -1;
                        ++xc;
                    }
                }
                if (xc < 2) continue;
                {
                    int a, b;
                    for (a = 1; a < xc; ++a)
                    {
                        XPainterFillCrossing key = crossings[a];
                        b = a - 1;
                        while (b >= 0 && crossings[b].m_x > key.m_x)
                        { crossings[b + 1] = crossings[b]; --b; }
                        crossings[b + 1] = key;
                    }
                }
                /* 行内常量色：轴对齐逆变换下 uy 与 px 无关（m12_inv=0、
                   透视系数为 0），取行首像素经同一 painterMapPoint 求值，
                   与逐像素路径逐位一致。 */
                if (!painterMapPoint(&inverse, (float)px0 + 0.5f, yc,
                                     &ux, &uy))
                    continue;
#if XPAINTER_BRUSH_ORIGIN_ON
                uy -= self->m_state.m_brushOriginY;
#endif
                if (fabsf(dy) > 1.0e-9f)
                    t = (uy - g->m_startY) / dy;
                else
                    t = 0.0f;
                if (!isfinite(t)) t = 0.0f;
                rowColor = painterGradientColorAt(g, t);
                rowColor = painterApplyOpacity(rowColor,
                                               self->m_state.m_opacity);
                {
                    int spanCount = painterBuildFillSpans(crossings, xc,
                                                          fillRule, spans);
                    for (j = 0; j + 1 < spanCount; j += 2)
                    {
                        int xl;
                        int xr;
                        if (!painterSpanPixelRange(spans[j], spans[j + 1],
                                                   &xl, &xr))
                            continue;
                        if (xl < px0) xl = px0;
                        if (xr > px1) xr = px1;
                        if (xl > xr) continue;
                        {
                            XRect span = { xl, py, xr - xl + 1, 1 };
                            if (!XPainter_fillRect(self, &span, rowColor))
                            {
                                if (heapStorage) XFree_Hybrid(heapStorage);
                                return false;
                            }
                        }
                    }
                }
            }
            if (heapStorage) XFree_Hybrid(heapStorage);
            return true;
        }
    }
    if (!gradient)
    {
        solidColor = painterApplyOpacity(color, self->m_state.m_opacity);
        bulkSolid = self->m_state.m_compositionMode ==
                        XPainterCompositionMode_Source ||
                    (self->m_state.m_compositionMode ==
                         XPainterCompositionMode_SourceOver &&
                     ((solidColor >> 24) & 255u) == 255u);
        /* 标准图案画刷逐像素采样，禁用整段快速填充。 */
        if (painterPatternActive(self))
            bulkSolid = false;
    }
    /* 半透明实色 span 快路径判定（P2 复扫 R-72 附带优化）：SourceOver
       + 半透明 alpha + ARGB32 目标 + 无图案/无路径裁剪/单矩形裁剪/
       无表面裁剪时，逐像素 putPixel 的四层裁剪判定与函数调用开销是
       图表面积序列（~15K 像素/帧，area 填充 1.2ms 的 ~90%）主成本。
       混合数学与 painterComposeColor SourceOver 通用分支逐位一致。 */
    int fastBlend = 0;
    unsigned fastSa = 0u, fastSr = 0u, fastSg = 0u, fastSb = 0u;
    unsigned fastSpR = 0u, fastSpG = 0u, fastSpB = 0u, fastIsr = 255u;
    uint8_t* fastBits = NULL;
    int fastBpl = 0;
    {
        if (!gradient && !bulkSolid &&
            self->m_state.m_compositionMode ==
                XPainterCompositionMode_SourceOver &&
            ((solidColor >> 24) & 255u) != 0u &&
            ((solidColor >> 24) & 255u) != 255u &&
            XImage_format(self->m_image) == XImageFormat_ARGB32 &&
            !painterPatternActive(self) &&
            !self->m_state.m_hasClipPath &&
            self->m_state.m_clipRegion.count <= 1 &&
            !g_surfaceClipActive)
        {
            fastBlend = 1;
            fastSa = (solidColor >> 24) & 255u;
            fastSr = (solidColor >> 16) & 255u;
            fastSg = (solidColor >> 8) & 255u;
            fastSb = solidColor & 255u;
            fastIsr = 255u - fastSa;
            fastSpR = painterMul255(fastSr, fastSa);
            fastSpG = painterMul255(fastSg, fastSa);
            fastSpB = painterMul255(fastSb, fastSa);
            fastBits = XImage_bits(self->m_image);
            fastBpl = XImage_bytesPerLine(self->m_image);
            /* 行界收口到裁剪矩形（等价 putPixel 的逐像素 y 判定）。 */
            if (self->m_state.m_hasClip)
            {
                if (py0 < self->m_state.m_clipRect.y)
                    py0 = self->m_state.m_clipRect.y;
                if (py1 >= self->m_state.m_clipRect.y +
                               self->m_state.m_clipRect.height)
                    py1 = self->m_state.m_clipRect.y +
                          self->m_state.m_clipRect.height - 1;
            }
        }
    }
    for (py = py0; py <= py1; ++py)
    {
        float yc = (float)py + 0.5f;
        int xc = 0;
        int j;
        for (j = 0; j < n; ++j)
        {
            int k = (j + 1) % n;
            float ay = dty[j], by = dty[k];
            if ((ay <= yc && by > yc) || (by <= yc && ay > yc))
            {
                float t = (yc - ay) / (by - ay);
                crossings[xc].m_x = dtx[j] + t * (dtx[k] - dtx[j]);
                crossings[xc].m_direction = by > ay ? 1 : -1;
                ++xc;
            }
        }
        if (xc < 2) continue;
        {
            int a, b;
            for (a = 1; a < xc; ++a)
            {
                XPainterFillCrossing key = crossings[a];
                b = a - 1;
                while (b >= 0 && crossings[b].m_x > key.m_x)
                { crossings[b + 1] = crossings[b]; --b; }
                crossings[b + 1] = key;
            }
        }
        {
            int spanCount = painterBuildFillSpans(crossings, xc,
                                                   fillRule, spans);
            for (j = 0; j + 1 < spanCount; j += 2)
        {
            int xl;
            int xr;
            int px;
            if (!painterSpanPixelRange(spans[j], spans[j + 1], &xl, &xr))
                continue;
            if (xl < px0) xl = px0;
            if (xr > px1) xr = px1;
            if (bulkSolid && xl <= xr)
            {
                bool clipped = false;
#if XPAINTER_CLIP_ON
                clipped = self->m_state.m_hasClip;
#endif /* XPAINTER_CLIP_ON */
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
                if (clipped && self->m_state.m_hasClipPath)
                {
                    /* 精确路径裁剪：整段 fillRect 越界，退逐像素
                       putPixel（其内做路径掩码与运算）。 */
                    for (px = xl; px <= xr; ++px)
                        painterRaster_putPixel(self, px, py, solidColor);
                }
                else
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
                if (clipped && self->m_state.m_clipRegion.count != 1)
                {
                    for (px = xl; px <= xr; ++px)
                        if (XRegion_contains(&self->m_state.m_clipRegion,
                                             px, py))
                            painterRaster_putPixel(self, px, py, solidColor);
                }
                else if (clipped)
                {
                    XRect clip = self->m_state.m_clipRegion.rects[0];
                    if (xl < clip.x) xl = clip.x;
                    if (xr >= clip.x + clip.width)
                        xr = clip.x + clip.width - 1;
                    if (xl <= xr && py >= clip.y &&
                        py < clip.y + clip.height)
                    {
                        XRect span = { xl, py, xr - xl + 1, 1 };
                        XImage_fillRect(self->m_image, &span, solidColor);
                    }
                }
                else
                {
                    /* 无裁剪（clipped=0）：整段直接填充。此 else 曾
                       缺失——无裁剪的 ScanFill 填充（winding/多边形
                       回归）整段丢失。 */
                    XRect span = { xl, py, xr - xl + 1, 1 };
                    XImage_fillRect(self->m_image, &span, solidColor);
                }
#elif XPAINTER_CLIP_ON
#if XPAINTER_PATH_ON
                if (clipped && self->m_state.m_hasClipPath)
                {
                    /* 精确路径裁剪（无区域构建）：逐像素 putPixel 做掩码
                       与运算，防止整段 fillRect 越过路径边界。 */
                    for (px = xl; px <= xr; ++px)
                        painterRaster_putPixel(self, px, py, solidColor);
                }
                else if (clipped)
#else
                if (clipped)
#endif /* XPAINTER_PATH_ON */
                {
                    int clipLeft = self->m_state.m_clipRect.x;
                    int clipRight = clipLeft + self->m_state.m_clipRect.width - 1;
                    if (xl < clipLeft) xl = clipLeft;
                    if (xr > clipRight) xr = clipRight;
                    if (xl <= xr && py >= self->m_state.m_clipRect.y &&
                        py < self->m_state.m_clipRect.y +
                                      self->m_state.m_clipRect.height)
                    {
                        XRect span = { xl, py, xr - xl + 1, 1 };
                        XImage_fillRect(self->m_image, &span, solidColor);
                    }
                }
                else
                {
                    XRect span = { xl, py, xr - xl + 1, 1 };
                    XImage_fillRect(self->m_image, &span, solidColor);
                }
#else
                /* 无裁剪能力构建：直接填充（clipped 恒为 false）。 */
                if (!clipped)
                {
                    XRect span = { xl, py, xr - xl + 1, 1 };
                    XImage_fillRect(self->m_image, &span, solidColor);
                }
#endif /* XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON */
            }
            else if (fastBlend && xl <= xr)
            {
                /* 半透明实色 span 快路径：putPixel 的四层裁剪判定与
                   函数调用开销提升到行级/调用级（裁剪矩形 x/y 收口），
                   compose SourceOver 通用分支内联展开——混合数学与
                   painterComposeColor 逐位一致。 */
                uint8_t* rowBase = fastBits +
                                   (size_t)py * (size_t)fastBpl;
                int fx0 = xl;
                int fx1 = xr;
                int px2;
                if (self->m_state.m_hasClip)
                {
                    if (fx0 < self->m_state.m_clipRect.x)
                        fx0 = self->m_state.m_clipRect.x;
                    if (fx1 >= self->m_state.m_clipRect.x +
                                   self->m_state.m_clipRect.width)
                        fx1 = self->m_state.m_clipRect.x +
                              self->m_state.m_clipRect.width - 1;
                }
                for (px2 = fx0; px2 <= fx1; ++px2)
                {
                    uint8_t* d = rowBase + (size_t)px2 * 4u;
                    unsigned da = d[3];
                    unsigned dpR = painterMul255(d[2], da);
                    unsigned dpG = painterMul255(d[1], da);
                    unsigned dpB = painterMul255(d[0], da);
                    unsigned outA = fastSa + da;
                    unsigned outPR;
                    unsigned outPG;
                    unsigned outPB;
                    unsigned outR;
                    unsigned outG;
                    unsigned outB;
                    if (outA > 255u) outA = 255u;
                    outPR = fastSpR + painterMul255(dpR, fastIsr);
                    outPG = fastSpG + painterMul255(dpG, fastIsr);
                    outPB = fastSpB + painterMul255(dpB, fastIsr);
                    outR = painterUnpremultiply(outPR, outA);
                    outG = painterUnpremultiply(outPG, outA);
                    outB = painterUnpremultiply(outPB, outA);
                    d[0] = (uint8_t)outB;
                    d[1] = (uint8_t)outG;
                    d[2] = (uint8_t)outR;
                    d[3] = (uint8_t)outA;
                }
            }
            else for (px = xl; px <= xr; ++px)
            {
                uint32_t fc;
                if (gradient && haveInverse)
                {
#if XPAINTER_BRUSH_ON
                    float ux, uy;
                    if (painterMapPoint(&inverse, (float)px + 0.5f,
                                        (float)py + 0.5f, &ux, &uy))
                        fc = painterGradientColor(
                                &self->m_state.m_brush.m_gradient,
                                ux -
#if XPAINTER_BRUSH_ORIGIN_ON
                                    self->m_state.m_brushOriginX,
#else
                                    0.0f,
#endif
                                uy -
#if XPAINTER_BRUSH_ORIGIN_ON
                                    self->m_state.m_brushOriginY);
#else
                                    0.0f);
#endif
                    else
                        fc = color;
                    fc = painterApplyOpacity(fc, self->m_state.m_opacity);
#endif /* XPAINTER_BRUSH_ON */
                }
                else
                    fc = gradient ? painterApplyOpacity(color,
                                                        self->m_state.m_opacity)
                                  : solidColor;
                if (!painterPatternBit(self, px, py))
                    continue;
                painterRaster_putPixel(self, px, py, fc);
            }
        }
        }
    }
done:
    if (heapStorage) XFree_Hybrid(heapStorage);
    return true;
fail:
    if (heapStorage) XFree_Hybrid(heapStorage);
    return false;
}

/**
 * @brief      用一个多边形闭合填充当前画刷的颜色/渐变色。
 * @param self 绘制器指针。
 * @param n    顶点数。
 * @param uxs  用户坐标 X。
 * @param uys  用户坐标 Y。
 */
static bool painterFillPolygonShape(XPainter* self, int n,
                                    const float* uxs, const float* uys,
                                    XPainterFillRule fillRule)
{
    uint32_t brushColor;
    bool gradient = false;
    if (!self || n < 3) return self != NULL;
#if XPLATFORMINTEGRATION_ON && XGPU_ON
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
    /* GPU 会话 + 精确路径裁剪：AA 覆盖图/扫描填充的 GPU 通道不带路径
       掩码，软件光栅局部提交（重入时 m_gpuActive=false，逐像素掩码
       与运算由 putPixel/AA 覆盖完成）。 */
    if (self->m_gpuActive && painterClipPathActive(self))
    {
        PainterGpuPolyArgs args;
        args.m_n = n;
        args.m_uxs = uxs;
        args.m_uys = uys;
        args.m_fillRule = fillRule;
        if (xpainter_prof_requested())
            ++g_xpainterProf.m_bdPoly;
        return painterGpuSubmitSoftwareCommand(self, painterGpuPolyCommand,
                                               &args);
    }
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
#if XPAINTER_BRUSH_ON
    brushColor = self->m_state.m_brush.m_color;
    gradient = self->m_state.m_brush.m_style ==
                 XPainterBrushStyle_LinearGradientPattern ||
               self->m_state.m_brush.m_style ==
                 XPainterBrushStyle_RadialGradientPattern ||
               self->m_state.m_brush.m_style ==
                 XPainterBrushStyle_ConicalGradientPattern;
#else
    brushColor = self->m_state.m_brushColor;
#endif
    /* Qt 光栅引擎始终在设备空间按像素中心扫描多边形。图像后端即使
       使用纯色画刷也走同一路径；否则在缩放/旋转时会把用户空间整数
       扫描线误当成设备像素，导致边缘漏画或多画。Picture 后端仍在
       用户空间分解为 fillRect 命令，录制格式保持可移植。 */
    if (self->m_deviceKind == XPainterDevice_Image)
    {
        return painterScanFillDevice(self, n, uxs, uys, brushColor, gradient,
                                     fillRule);
    }
    return painterScanFillUser(self, n, uxs, uys, brushColor, gradient,
                               fillRule);
}

/**
 * @brief      一次填充包含多个子路径的复合轮廓。
 * @details    字形通常由外轮廓和一个或多个内轮廓组成。各轮廓必须在
 *             同一条扫描线上共同参与奇偶规则，否则内轮廓会被当作普通
 *             实心多边形填上。这里保留每个子路径的边界，但在扫描线中
 *             合并所有交点，从而正确保留字母的 counter（内部空洞）。
 */
#if XPAINTER_PATH_ON
/**
 * @brief      抗锯齿几何填充：设备坐标子路径 → 灰度覆盖图 → 混合/上屏。
 * @details    与裁剪掩码/GPU 渐变路径共用 `painterGlyphContoursAlphaCoverage`
 *             （4x4 面积子采样，subdiv=1 时为二值覆盖；原字形灰度分支
 *             已改走 FreeType smooth 光栅化器）。软件路径逐像素经
 *             putPixel 混合（裁剪/合成模式由既有路径处理）；GPU 会话
 *             活动时经 `XGpuRenderBackend_drawAlphaBitmap` 提交到 FBO
 *             ——修复 GPU 激活期间 fillPath/polygon 直写 m_image 导致
 *             的像素丢失（与文本丢失同根因）。几何不进字形图集（形状
 *             重复率低且尺寸大，直传上传）。
 * @param      contours 设备坐标子路径数组（调用方已完成变换映射）。
 * @param      fillRule 填充规则（OddEven/Winding，透传覆盖光栅器）。
 * @param      subdiv 每轴子采样数（Antialiasing 时 4，否则 1）。
 * @return     成功返回 true；分配失败返回 false（调用方回退二值）。
 */
static int painter8x16FloorInt(float value);
static int painter8x16CeilInt(float value);
static bool painterFillContoursAntialiased(XPainter* self,
    const PainterPathFillContour* contours, int contourCount,
    XPainterFillRule fillRule, uint32_t brushColor, int subdiv)
{
    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
    bool haveBounds = false;
    int left;
    int top;
    int width;
    int height;
    int c;
    int i;
    uint8_t* alpha = NULL;
    uint32_t ink;
    bool ok;
    /* fillRule 透传覆盖光栅器（对标 Qt raster 引擎 QRasterizer 按路径
       fillRule 生成 span）：此前此参数被忽略、覆盖光栅器恒按 OddEven
       展开，AA 开启或 GPU 会话时 Winding 填充的内部子路径交叉区被误判
       为空洞（非 AA 扫描线分支 painterFillPathContours 的
       painterBuildFillSpans 则一直正确）。 */
    for (c = 0; c < contourCount; ++c)
    {
        const PainterPathFillContour* contour = &contours[c];
        for (i = 0; i < contour->m_count; ++i)
        {
            float xValue = contour->m_xs[i];
            float yValue = contour->m_ys[i];
            if (!isfinite(xValue) || !isfinite(yValue))
                return false;
            if (!haveBounds)
            {
                minX = maxX = xValue;
                minY = maxY = yValue;
                haveBounds = true;
            }
            else
            {
                if (xValue < minX) minX = xValue;
                if (xValue > maxX) maxX = xValue;
                if (yValue < minY) minY = yValue;
                if (yValue > maxY) maxY = yValue;
            }
        }
    }
    if (!haveBounds) return true;
    left = painter8x16FloorInt(minX);
    top = painter8x16FloorInt(minY);
    width = painter8x16CeilInt(maxX) - left;
    height = painter8x16CeilInt(maxY) - top;
    if (width <= 0 || height <= 0) return true;
    if ((size_t)width > SIZE_MAX / (size_t)height) return false;
    alpha = (uint8_t*)XMalloc_System((size_t)width * (size_t)height);
    if (!alpha) return false;
    XMemset(alpha, 0, (size_t)width * (size_t)height);
    ok = painterGlyphContoursAlphaCoverage(contours, contourCount,
                                           -(float)left, -(float)top,
                                           alpha, width, height, subdiv,
                                           fillRule);
    if (!ok)
    {
        XFree_System(alpha);
        return false;
    }
    ink = painterApplyOpacity(brushColor, self->m_state.m_opacity);
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    if (self->m_gpuActive)
    {
        /* [M4a 2026-11-22] 精确路径裁剪：把裁剪掩码**烘进覆盖率缓冲**
           （与下方软件分支同一 painterMul255 乘序，mask 可为 AA 灰度），
           GPU 侧只需要矩形/区域 scissor。此前带路径裁剪的 AA 线条/填充
           整条走软件批画布（每段一次 flush+上传，实测 ~1000 段/秒、
           0.4ms/次，是 VK 整帧最大剩余成本）；烘焙后走同一
           drawAlphaBitmap 通道，像素与软件路径逐位同源。
           掩码来自会话级惰性缓存（painterClipMaskCoverageAt），按已
           冻结的设备空间路径建立，与 scissor 无关。
           多矩形区域裁剪仍不支持（scissor 表达不了，掩码也不含区域），
           保持原有拒绝并让调用方走软件局部提交。 */
        bool bakedMask = false;
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
        if (painterClipPathActive(self))
        {
            bool regionOk = true;
#if XPAINTER_CLIP_REGION_ON
            regionOk = self->m_state.m_clipRegion.count <= 1;
#endif
            if (regionOk)
            {
                int brow;
                for (brow = 0; brow < height; ++brow)
                {
                    int bcol;
                    for (bcol = 0; bcol < width; ++bcol)
                    {
                        size_t idx = (size_t)brow * (size_t)width +
                                     (size_t)bcol;
                        unsigned cv = alpha[idx];
                        if (cv == 0u) continue;
                        alpha[idx] = (uint8_t)painterMul255(
                            painterClipMaskCoverageAt(
                                self, left + bcol, top + brow),
                            cv);
                    }
                }
                bakedMask = true;
            }
        }
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
        /* 把当前裁剪状态同步到 GPU scissor：本路径（多边形/路径填充
           的覆盖图提交）不经过原语快速路径，文本等其他路径设置的
           scissor 会残留并裁掉本 quad（实测铁证：清除 scissor 后
           立即可见）。掩码已烘进覆盖图时临时清路径位，让矩形/区域/
           表面裁剪仍能生效（apply 内部只看路径位决定是否拒绝）。 */
        painterGpuBatchFlush(); /* 批量：待定批先回 FBO，再设裁剪。 */
        if (bakedMask)
        {
            bool hadPath = self->m_state.m_hasClipPath;
            self->m_state.m_hasClipPath = false;
            ok = painterGpuApplyStateClip(self);
            self->m_state.m_hasClipPath = hadPath;
        }
        else
            ok = painterGpuApplyStateClip(self);
        if (!ok)
        {
            XFree_System(alpha);
            return false;
        }
        if (xpainter_prof_requested())
        {
            ++g_xpainterProf.m_alphaBitmapCount;
            if (g_xpainterCoverageFamily == 1)
                ++g_xpainterProf.m_abLine;
            else
                ++g_xpainterProf.m_abFill;
        }
        ok = XGpuRenderBackend_drawAlphaBitmap(
            self->m_gpuBackend, alpha, width, height, width,
            left, top, ink, 1.0f,
            self->m_state.m_compositionMode ==
                XPainterCompositionMode_SourceOver);
        XFree_System(alpha);
        return ok;
    }
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
    {
        int row;
        for (row = 0; row < height; ++row)
        {
            int column;
            for (column = 0; column < width; ++column)
            {
                unsigned coverage = alpha[(size_t)row * (size_t)width +
                                          (size_t)column];
                uint32_t pixel;
                if (coverage == 0u) continue;
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
                /* 精确路径裁剪：形状覆盖率 × 路径覆盖掩码（对标 Qt
                   raster 引擎裁剪掩码与形状 AA 的逐像素相乘），边界
                   保持双重抗锯齿；掩码为 0 的像素直接跳过。 */
                if (painterClipPathActive(self))
                {
                    unsigned mask = painterClipMaskCoverageAt(
                        self, left + column, top + row);
                    coverage = painterMul255(mask, coverage);
                    if (coverage == 0u) continue;
                }
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
                if (coverage >= 255u) pixel = ink;
                else
                {
                    pixel = (ink & 0x00ffffffu) |
                            ((uint32_t)((coverage *
                                ((ink >> 24) & 0xffu) + 127u) / 255u)
                             << 24);
                }
                painterRaster_putPixel(self, left + column, top + row,
                                       pixel);
            }
        }
    }
    XFree_System(alpha);
    return true;
}

/**
 * @brief      线段裁剪（Liang-Barsky 参数化）。
 * @details    AA 覆盖图按线段包围盒分配内存：先把线段按浮点精度裁到
 *             目标位图外扩盒内，防止超大坐标的线段（部分可见）申请
 *             巨大 alpha 缓冲；裁剪只影响不可见部分，可见输出不变。
 * @return     true 时输出裁剪后端点；false 表示线段完全在界外。
 */
static bool painterRaster_lineClipToBounds(float x0, float y0,
                                           float x1, float y1,
                                           float minX, float minY,
                                           float maxX, float maxY,
                                           float* outX0, float* outY0,
                                           float* outX1, float* outY1)
{
    float dx = x1 - x0;
    float dy = y1 - y0;
    float t0 = 0.0f;
    float t1 = 1.0f;
    /* p/q 按 left/right/bottom/top 四边成对（标准 Liang-Barsky）。 */
    const float p[4] = { -dx, dx, -dy, dy };
    const float q[4] = { x0 - minX, maxX - x0, y0 - minY, maxY - y0 };
    int i;
    for (i = 0; i < 4; ++i)
    {
        if (p[i] == 0.0f)
        {
            if (q[i] < 0.0f) return false; /* 与该边平行且在界外。 */
        }
        else
        {
            float r = q[i] / p[i];
            if (p[i] < 0.0f)
            {
                if (r > t1) return false;
                if (r > t0) t0 = r;
            }
            else
            {
                if (r < t0) return false;
                if (r < t1) t1 = r;
            }
        }
    }
    *outX0 = x0 + t0 * dx;
    *outY0 = y0 + t0 * dy;
    *outX1 = x0 + t1 * dx;
    *outY1 = y0 + t1 * dy;
    return t0 < t1; /* 退化（擦边缩成一点）时按不可见处理。 */
}

/**
 * @brief      线段抗锯齿光栅：设备坐标线段 → 笔宽四边形 → 灰度覆盖合成。
 * @details    对标 Qt raster 引擎开启 QPainter::Antialiasing 后的浮点
 *             描边管线：把线段沿法线向两侧各偏移半线宽构成封闭四边形
 *             （覆盖率用多边形面积口径估计），复用填充 AA 通道的
 *             `painterFillContoursAntialiased`（4x4 面积子采样生成
 *             灰度覆盖图 → 逐像素 putPixel 既有混合通道），因此裁剪/
 *             透明度/合成模式语义与填充 AA 完全同源，不新写混合器。
 *             坐标口径：覆盖光栅器（painterGlyphContoursAlphaCoverage）
 *             以整数设备坐标为像素中心（采样点 i-0.5+[0.125..0.875]），
 *             故端点直接使用设备整数坐标，AA 线与硬边 Bresenham 覆盖
 *             同一组像素。笔帽对标 Qt 默认 SquareCap：两端沿方向各
 *             延伸半线宽（FlatCap 不延伸；RoundCap 本批次近似为方帽，
 *             折线拐角因此自然填补缝隙）。笔宽已由调用方按有效变换
 *             缩放（P0 批次引入，设备像素口径）。
 * @param      width 已缩放的笔宽（>=1，设备像素）。
 * @return     成功返回 true；完全在界外返回 true（无可见输出）。
 */
/* [2026-11-03 亚像素 AA] 端点改为 float：整数入口照旧传整值（行为零
 * 变化），QLineF 入口（drawLine_3）在 Antialiasing 下传**未取整**的
 * 浮点端点——对标 Qt raster（QRasterPaintEngine::drawLines + QLineF
 * 走浮点覆盖率光栅化，亚像素定位是 AA 线的核心价值；取整后再 AA 等
 * 于白做）。GPU 重入路径保守取整（局部画布软件重放本就以整数落）。 */
static bool painterRaster_drawLineAntialiased(XPainter* self, float fix1,
                                              float fiy1, float fix2,
                                              float fiy2,
                                              int width)
{
    float ax, ay, bx, by, dx, dy, len, hw, nx, ny, extend, ex, ey;
    float clipMinX, clipMinY, clipMaxX, clipMaxY;
    float xs[4];
    float ys[4];
    PainterPathFillContour contour;
    if (!self || !self->m_image) return false;
    if (width < 1) width = 1;
    hw = (float)width * 0.5f;
    /* 内存护栏：覆盖图按线段包围盒分配，先把线段裁到位图外扩盒内
       （外扩 hw+1 覆盖笔帽延伸与边缘像素），超大坐标不产生巨缓冲。 */
    clipMinX = -1.0f - hw;
    clipMinY = -1.0f - hw;
    clipMaxX = (float)XImage_width(self->m_image) + hw;
    clipMaxY = (float)XImage_height(self->m_image) + hw;
    ax = fix1;
    ay = fiy1;
    bx = fix2;
    by = fiy2;
    if (!painterRaster_lineClipToBounds(ax, ay, bx, by,
                                        clipMinX, clipMinY,
                                        clipMaxX, clipMaxY,
                                        &ax, &ay, &bx, &by))
        return true;
    dx = bx - ax;
    dy = by - ay;
    len = sqrtf(dx * dx + dy * dy);
    if (!(len > 0.0f) || !isfinite(len)) return true;
    nx = -dy / len * hw; /* 单位法线 × 半线宽（四边形短边方向）。 */
    ny = dx / len * hw;
    extend = hw;         /* 对标 Qt 默认 SquareCap。 */
#if XPAINTER_PENSTYLE_ON
    if (self->m_state.m_penCap == XPainterPenCapStyle_FlatCap)
        extend = 0.0f;
#endif /* XPAINTER_PENSTYLE_ON */
    ex = dx / len * extend;
    ey = dy / len * extend;
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    /* [M4-1 2026-11-22] GPU 解析 AA 线段（opt-in XGPU_AA_LINE=1）：把
       中心线/半线宽交给驱动做片元覆盖率羽化，替代 CPU 覆盖率光栅 +
       drawAlphaBitmap 上传。只接无路径裁剪、单矩形/无裁剪、Source/
       SourceOver 的形态；路径掩码/多矩形区域保持下方 CPU 覆盖率路径
       （逐位旧行为）。驱动返回 false 时本段未提交任何绘制（append 失败
       不入批），直接落回 CPU 路径。 */
    if (self->m_gpuActive && self->m_gpuBackend &&
        xpainter_gpu_aa_line_requested() &&
        !painterClipPathActive(self) &&
        (self->m_state.m_compositionMode ==
             XPainterCompositionMode_SourceOver ||
         self->m_state.m_compositionMode == XPainterCompositionMode_Source))
    {
        uint32_t penColor = painterApplyOpacity(self->m_state.m_penColor,
                                                self->m_state.m_opacity);
        unsigned aa = (penColor >> 24) & 0xffu;
        uint32_t premul =
            ((uint32_t)aa << 24) |
            ((uint32_t)(((((penColor >> 16) & 0xffu) * aa) + 127u) / 255u)
             << 16) |
            ((uint32_t)(((((penColor >> 8) & 0xffu) * aa) + 127u) / 255u)
             << 8) |
            (uint32_t)((((penColor & 0xffu) * aa) + 127u) / 255u);
        painterGpuBatchFlush();
        if (painterGpuApplyStateClip(self) &&
            XGpuRenderBackend_drawAaLine(
                self->m_gpuBackend, ax, ay, bx, by, hw,
                extend > 0.0f ? 1 : 0, premul,
                self->m_state.m_compositionMode ==
                    XPainterCompositionMode_SourceOver))
            return true;
    }
#endif
    /* 顶点按绕行序：起点+法线 → 终点+法线 → 终点-法线 → 起点-法线。 */
    xs[0] = ax - ex + nx; ys[0] = ay - ey + ny;
    xs[1] = bx + ex + nx; ys[1] = by + ey + ny;
    xs[2] = bx + ex - nx; ys[2] = by + ey - ny;
    xs[3] = ax - ex - nx; ys[3] = ay - ey - ny;
    contour.m_xs = xs;
    contour.m_ys = ys;
    contour.m_count = 4;
    contour.m_closed = true;
    /* 复用填充 AA 通道：subdiv=4（4x4 面积子采样，与多边形/路径填充
       同一覆盖率口径）。透明度由 painterFillContoursAntialiased 内部
       按 m_opacity 统一施加，故传原始笔色避免二次缩放；GPU 会话在
       该函数内经 drawAlphaBitmap 提交（与填充 AA 一致）。 */
    {
        int savedFamily = g_xpainterCoverageFamily;
        bool ok;
        g_xpainterCoverageFamily = 1; /* 归因：AA 线条族（见提交点注释）。 */
        ok = painterFillContoursAntialiased(self, &contour, 1,
                                            XPainterFillRule_OddEven,
                                            self->m_state.m_penColor, 4);
        g_xpainterCoverageFamily = savedFamily;
        return ok;
    }
}
#endif /* XPAINTER_PATH_ON */

static bool painterFillPathContours(XPainter* self,
                                   const PainterPathFillContour* contours,
                                   int contourCount,
                                   XPainterFillRule fillRule)
{
    PainterPathFillContour* workContours = NULL;
    XPainterFillCrossing* crossings = NULL;
    float* spans = NULL;
    float* mappedXs = NULL;
    float* mappedYs = NULL;
    size_t totalPoints = 0;
    size_t pointBytes;
    size_t viewBytes;
    size_t crossingBytes;
    size_t spanBytes;
    float minY = 0.0f;
    float maxY = 0.0f;
    int y0;
    int y1;
    int c;
    bool haveBounds = false;
    bool device;
    XImageTransform transform;
    XImageTransform inverse;
    bool haveInverse = false;
    uint32_t brushColor;
    bool gradient = false;

    if (!self || !contours || contourCount <= 0 ||
        self->m_deviceKind == XPainterDevice_None)
        return false;

#if XPAINTER_BRUSH_ON
    brushColor = self->m_state.m_brush.m_color;
    gradient = self->m_state.m_brush.m_style ==
                   XPainterBrushStyle_LinearGradientPattern ||
               self->m_state.m_brush.m_style ==
                   XPainterBrushStyle_RadialGradientPattern ||
               self->m_state.m_brush.m_style ==
                   XPainterBrushStyle_ConicalGradientPattern;
#else
    brushColor = self->m_state.m_brushColor;
#endif

    if ((size_t)contourCount > ((size_t)-1) / sizeof(*workContours))
        return false;
    viewBytes = (size_t)contourCount * sizeof(*workContours);
    for (c = 0; c < contourCount; ++c)
    {
        const PainterPathFillContour* contour = &contours[c];
        if (!contour->m_xs || !contour->m_ys || contour->m_count < 0)
            return false;
        if ((size_t)contour->m_count > ((size_t)-1) - totalPoints)
            return false;
        totalPoints += (size_t)contour->m_count;
    }
    if (totalPoints < 3 ||
        totalPoints > ((size_t)-1) / sizeof(*crossings) ||
        totalPoints > ((size_t)-1) / sizeof(*spans))
        return true;
    crossingBytes = totalPoints * sizeof(*crossings);
    spanBytes = totalPoints * sizeof(*spans);

    workContours = (PainterPathFillContour*)XMalloc_Hybrid(viewBytes);
    crossings = (XPainterFillCrossing*)XMalloc_Hybrid(crossingBytes);
    spans = (float*)XMalloc_Hybrid(spanBytes);
    if (!workContours || !crossings || !spans)
        goto fail;

    device = self->m_deviceKind == XPainterDevice_Image;
    if (device)
    {
        if (totalPoints > ((size_t)-1) / (sizeof(float) * 2u))
            goto fail;
        pointBytes = totalPoints * sizeof(float) * 2u;
        mappedXs = (float*)XMalloc_Hybrid(pointBytes);
        if (!mappedXs)
            goto fail;
        mappedYs = mappedXs + totalPoints;
        if (!painterEffectiveTransform(&self->m_state, &transform))
            goto fail;
    }

    {
        size_t pointOffset = 0;
        for (c = 0; c < contourCount; ++c)
        {
            const PainterPathFillContour* source = &contours[c];
            PainterPathFillContour* target = &workContours[c];
            int i;
            target->m_count = source->m_count;
            target->m_closed = source->m_closed;
            if (device)
            {
                target->m_xs = mappedXs + pointOffset;
                target->m_ys = mappedYs + pointOffset;
                for (i = 0; i < source->m_count; ++i)
                {
                    if (!painterMapPoint(&transform, source->m_xs[i],
                                         source->m_ys[i],
                                         &target->m_xs[i],
                                         &target->m_ys[i]))
                        goto fail;
                }
            }
            else
            {
                target->m_xs = source->m_xs;
                target->m_ys = source->m_ys;
            }
            for (i = 0; i < target->m_count; ++i)
            {
                float y = target->m_ys[i];
                if (!isfinite(y))
                    goto fail;
                if (!haveBounds)
                {
                    minY = maxY = y;
                    haveBounds = true;
                }
                else
                {
                    if (y < minY) minY = y;
                    if (y > maxY) maxY = y;
                }
            }
            pointOffset += (size_t)source->m_count;
        }
    }

#if XPAINTER_PATH_ON
    /* 渐变+GPU 快速路径（方向 B）：覆盖图×LUT 单次提交，替代逐像素
       软件取色的批量局部提交。不满足门控时走下方覆盖图分支。 */
    if (gradient && self->m_gpuActive && haveBounds)
    {
        XRect pathBounds;
        const XPainterGradient* bg = &self->m_state.m_brush.m_gradient;
        float minX = 1e9f, maxX = -1e9f;
        int ci2, pi2;
        for (ci2 = 0; ci2 < contourCount; ++ci2) {
            const PainterPathFillContour* ct = &workContours[ci2];
            for (pi2 = 0; pi2 < ct->m_count; ++pi2) {
                if (ct->m_xs[pi2] < minX) minX = ct->m_xs[pi2];
                if (ct->m_xs[pi2] > maxX) maxX = ct->m_xs[pi2];
            }
        }
        pathBounds.x = (int)minX;
        pathBounds.y = (int)minY;
        pathBounds.width = (int)(maxX - minX) + 1;
        pathBounds.height = (int)(maxY - minY) + 1;
        if (painterGpuFillPathGradient(self, workContours, contourCount,
                                       &pathBounds, bg, fillRule))
            goto done; /* 成功早退也须释放四临时缓冲（done: 统一释放并
                          return true，语义不变；XFree_Hybrid(NULL) 安全） */
        /* 门控不满足：继续走下方覆盖图/扫描线路径。 */
    }
    /* 抗锯齿（Antialiasing 提示）时的填充：光栅化到灰度覆盖图再混合/
       上屏。GPU 会话实心填充改走下方扫描线跨距 → fillRect（GL 原语，
       与软件扫描填充同像素同裁剪；撕裂协议调和 2026-09-28，理由同
       painterScanFillDevice 同款改动）。gradient 笔刷逐像素取色，维持
       既有直画路径（边界注明）。 */
    if (device && !gradient)
    {
        bool antialias = false;
#if XPAINTER_RENDERHINT_ON
        antialias = (self->m_state.m_renderHints &
                     XPainterRenderHint_Antialiasing) != 0u;
#endif /* XPAINTER_RENDERHINT_ON */
        if (antialias)
        {
            /* 暂存返回值经 done:/fail: 统一释放四临时缓冲后返回，
               返回值语义与直接 return 完全一致（true→done→true，
               false→fail→false），修复成功/失败早退的确定性泄漏。 */
            bool filled = painterFillContoursAntialiased(
                self, workContours, contourCount, fillRule, brushColor, 4);
            if (filled)
                goto done;
            goto fail;
        }
    }
    /* [P1-2 GPU 唯一渲染器 2026-11-21] 剩余的非 AA 填充（渐变笔刷、
       非行常量渐变等）在下方设备扫描线分支里是**逐像素
       painterRaster_putPixel 直写 self->m_image**——而 GPU 会话（尤其
       窗口直通 swap 上屏）的可见性真相源是 FBO，这些像素不会出现在
       屏幕上（实色走扫描线内 XPainter_fillRect 的 GPU 快径，AA 走上
       方覆盖图通道，只有本类是缺口）。
       改走软件局部提交：软件光栅画到透明批画布，冲批时按脏区上传——
       与 painterScanFillDevice 的 GPU 画布重入同款（该处注释
       XGPU_POLY_FILL_CANVAS）。重入时 m_gpuActive 已置 false，不会再
       回到本分支。 */
    if (device && self->m_gpuActive && haveBounds &&
        !painterPatternActive(self))
    {
        /* [M3b GPU 唯一渲染器 2026-11-22] fillPath 的非 AA 填充优先走
           跨距批（painterGpuSpanFillContours）：与软件扫描线逐位同算法，
           驱动一次提交，不再「画布重入 → 脏区上传」。覆盖实色与行常量
           垂直线性渐变；其余形态（径向/斜向渐变、图案、路径裁剪、
           多矩形裁剪）由核心返回 false，落回下方画布路径兜底。 */
        bool spanDone = false;
        {
            XPainterCompositionMode comp = self->m_state.m_compositionMode;
            if (xgpu_span_gpu_requested() &&
                (comp == XPainterCompositionMode_Source ||
                 comp == XPainterCompositionMode_SourceOver))
            {
                bool sourceOver = comp == XPainterCompositionMode_SourceOver;
                if (!gradient)
                {
                    spanDone = painterGpuSpanFillContours(
                        self, workContours, contourCount, fillRule, NULL,
                        false,
                        painterApplyOpacity(brushColor,
                                            self->m_state.m_opacity),
                        sourceOver);
                }
                else if (self->m_state.m_brush.m_style ==
                         XPainterBrushStyle_LinearGradientPattern)
                {
                    const XPainterGradient* sg =
                        &self->m_state.m_brush.m_gradient;
                    XImageTransform spanInverse;
                    if (sg->m_type == XPainterGradientType_Linear &&
                        fabsf(sg->m_endY - sg->m_startY) > 1.0e-9f &&
                        fabsf(sg->m_startX - sg->m_endX) <= 1.0e-6f &&
                        painterMatrixInvert(&transform, &spanInverse) &&
                        fabsf(spanInverse.m12) < 1.0e-6f &&
                        fabsf(spanInverse.m13) < 1.0e-6f)
                        spanDone = painterGpuSpanFillContours(
                            self, workContours, contourCount, fillRule,
                            &spanInverse, true, 0u, sourceOver);
                }
            }
        }
        if (xpainter_prof_requested())
        {
            if (spanDone)
                ++g_xpainterProf.m_spanOk;
            else if (gradient)
                ++g_xpainterProf.m_spanFailGrad;
            else
                ++g_xpainterProf.m_spanFailSolid;
        }
        if (spanDone) goto done;
        {
            PainterGpuFillContoursArgs pathArgs;
            XRect pathRect;
            float pMinX = 1e9f;
            float pMaxX = -1e9f;
            int ci3;
            bool filled;
            for (ci3 = 0; ci3 < contourCount; ++ci3)
            {
                const PainterPathFillContour* ct3 = &workContours[ci3];
                int pi3;
                for (pi3 = 0; pi3 < ct3->m_count; ++pi3)
                {
                    if (ct3->m_xs[pi3] < pMinX) pMinX = ct3->m_xs[pi3];
                    if (ct3->m_xs[pi3] > pMaxX) pMaxX = ct3->m_xs[pi3];
                }
            }
            pathArgs.m_contours = workContours;
            pathArgs.m_contourCount = contourCount;
            pathArgs.m_fillRule = fillRule;
            pathRect.x = (int)pMinX;
            pathRect.y = (int)minY;
            pathRect.width = (int)(pMaxX - pMinX) + 1;
            pathRect.height = (int)(maxY - minY) + 1;
            filled = painterGpuSubmitSoftwareCommandRect(
                self, painterGpuFillContoursCommand, &pathArgs, &pathRect);
            /* [P2-3] 与 painterScanFillDevice 同口径：不在此立即冲批，
               批画布跨后续填充存续；顺序由后续原语的冲批点与
               XPainter_end 保证。 */
            if (!filled)
                goto fail;
            goto done;
        }
    }
#endif /* XPAINTER_PATH_ON */

    if (!haveBounds || !painterSpanPixelRange(minY, maxY, &y0, &y1))
        goto done;
    if (device)
    {
        if (y0 < 0) y0 = 0;
        if (y1 >= XImage_height(self->m_image))
            y1 = XImage_height(self->m_image) - 1;
        if (y0 > y1)
            goto done;
        if (gradient)
            haveInverse = painterMatrixInvert(&transform, &inverse);
    }

    for (int py = y0; py <= y1; ++py)
    {
        float yc = (float)py + 0.5f;
        int crossingCount = 0;
        int j;
        for (c = 0; c < contourCount; ++c)
        {
            const PainterPathFillContour* contour = &workContours[c];
            if (contour->m_count < 2)
                continue;
            for (j = 0; j < contour->m_count; ++j)
            {
                int k = (j + 1) % contour->m_count;
                float ay = contour->m_ys[j];
                float by = contour->m_ys[k];
                if ((ay <= yc && by > yc) || (by <= yc && ay > yc))
                {
                    float t = (yc - ay) / (by - ay);
                    crossings[crossingCount].m_x =
                        contour->m_xs[j] + t *
                        (contour->m_xs[k] - contour->m_xs[j]);
                    crossings[crossingCount].m_direction = by > ay ? 1 : -1;
                    ++crossingCount;
                }
            }
        }
        if (crossingCount < 2)
            continue;
        for (j = 1; j < crossingCount; ++j)
        {
            XPainterFillCrossing key = crossings[j];
            int k = j - 1;
            while (k >= 0 && crossings[k].m_x > key.m_x)
            {
                crossings[k + 1] = crossings[k];
                --k;
            }
            crossings[k + 1] = key;
        }
        {
            int spanCount = painterBuildFillSpans(crossings, crossingCount,
                                                   fillRule, spans);
            for (j = 0; j + 1 < spanCount; j += 2)
            {
                int xl;
                int xr;
                if (!painterSpanPixelRange(spans[j], spans[j + 1],
                                           &xl, &xr))
                    continue;
                if (!device)
                {
                    XRect r;
                    uint32_t color = brushColor;
                    if (gradient)
                    {
#if XPAINTER_BRUSH_ON
                        const XPainterGradient* g =
                            &self->m_state.m_brush.m_gradient;
                        color = painterGradientColor(
                            g, (float)(xl + xr) * 0.5f -
#if XPAINTER_BRUSH_ORIGIN_ON
                            self->m_state.m_brushOriginX,
#else
                            0.0f,
#endif
                            (float)py -
#if XPAINTER_BRUSH_ORIGIN_ON
                            self->m_state.m_brushOriginY);
#else
                            0.0f);
#endif
#endif
                    }
                    r.x = xl;
                    r.y = py;
                    r.width = xr - xl + 1;
                    r.height = 1;
                    if (!XPainter_fillRect(self, &r, color))
                        goto fail;
                }
                else
                {
                    int width = XImage_width(self->m_image);
                    int height = XImage_height(self->m_image);
                    int px;
                    if (xl < 0) xl = 0;
                    if (xr >= width) xr = width - 1;
                    if (xl > xr || py < 0 || py >= height)
                        continue;
                    for (px = xl; px <= xr; ++px)
                    {
                        uint32_t color = brushColor;
                        if (gradient && haveInverse)
                        {
#if XPAINTER_BRUSH_ON
                            float ux;
                            float uy;
                            if (painterMapPoint(&inverse, (float)px + 0.5f,
                                                (float)py + 0.5f,
                                                &ux, &uy))
                            {
                                color = painterGradientColor(
                                    &self->m_state.m_brush.m_gradient,
                                    ux -
#if XPAINTER_BRUSH_ORIGIN_ON
                                    self->m_state.m_brushOriginX,
#else
                                    0.0f,
#endif
                                    uy -
#if XPAINTER_BRUSH_ORIGIN_ON
                                    self->m_state.m_brushOriginY);
#else
                                    0.0f);
#endif
                            }
#endif
                        }
                        painterRaster_putPixel(
                            self, px, py,
                            painterApplyOpacity(color,
                                                self->m_state.m_opacity));
                    }
                }
            }
        }
    }

done:
    XFree_Hybrid(mappedXs);
    XFree_Hybrid(workContours);
    XFree_Hybrid(crossings);
    XFree_Hybrid(spans);
    return true;
fail:
    XFree_Hybrid(mappedXs);
    XFree_Hybrid(workContours);
    XFree_Hybrid(crossings);
    XFree_Hybrid(spans);
    return false;
}

#if XPAINTER_PATH_ON
/**
 * @brief      路径覆盖光栅化：二值（subdiv=1）或 NxN 面积子采样灰度。
 * @details    每个像素划分 subdiv x subdiv 个子采样点；对每条子扫描线
 *             求交、排序并按 fillRule（对标 Qt raster 引擎
 *             QRasterizer::rasterizeLine 后按
 *             Qt::OddEvenFill/WindingFill 展开生成 span 的口径）展开
 *             为填充区间，统计落在区间内的子点数，覆盖率线性映射为
 *             8 位灰度。subdiv=1 时与既有二值行为逐字节一致（像素
 *             中心单点判定）；subdiv=4 即抗锯齿灰度（与 GPU 图集缓存
 *             同源，软/GPU 逐像素一致）。
 *             该函数只写调用方提供的缓冲，不触碰任何绘制器状态。
 * @param      contours 已展平子路径数组。
 * @param      contourCount 子路径数量。
 * @param      offsetX/offsetY 路径坐标到 alpha 图坐标的平移量。
 * @param      alpha 目标缓冲（width*height 字节，由调用方分配并清零）。
 * @param      subdiv 每轴子采样数（>=1）。
 * @param      fillRule 填充规则（OddEven/Winding；此前恒 OddEven，
 *             是 AA/GPU 路径 Winding 填充出现孔洞的根因）。
 * @return     成功返回 true；参数非法或内存分配失败返回 false。
 */
static bool painterGlyphContoursAlphaCoverage(
    const PainterPathFillContour* contours, int contourCount, float offsetX,
    float offsetY, uint8_t* alpha, int width, int height, int subdiv,
    XPainterFillRule fillRule)
{
    PainterPathFillContour* workContours = NULL;
    XPainterFillCrossing* crossings = NULL;
    float* spans = NULL;
    float* mappedXs = NULL;
    float* mappedYs = NULL;
    unsigned* counts = NULL;
    size_t totalPoints = 0;
    size_t pointBytes;
    size_t viewBytes;
    size_t crossingBytes;
    size_t spanBytes;
    float minY = 0.0f;
    float maxY = 0.0f;
    int y0;
    int y1;
    int c;
    int i;
    int py;
    bool haveBounds = false;

    if (!contours || contourCount <= 0 || !alpha ||
        width <= 0 || height <= 0 || subdiv < 1)
    {
        return false;
    }
    viewBytes = (size_t)contourCount * sizeof(*workContours);
    for (c = 0; c < contourCount; ++c)
    {
        const PainterPathFillContour* contour = &contours[c];
        if (!contour->m_xs || !contour->m_ys || contour->m_count < 0)
            return false;
        if ((size_t)contour->m_count > ((size_t)-1) - totalPoints)
            return false;
        totalPoints += (size_t)contour->m_count;
    }
    if (totalPoints < 3 ||
        totalPoints > ((size_t)-1) / sizeof(*crossings) ||
        totalPoints > ((size_t)-1) / sizeof(*spans))
    {
        return true; /* 退化路径：无有效覆盖，缓冲保持清零。 */
    }
    crossingBytes = totalPoints * sizeof(*crossings);
    spanBytes = totalPoints * sizeof(*spans);
    if (totalPoints > ((size_t)-1) / (sizeof(float) * 2u))
        return false;
    pointBytes = totalPoints * sizeof(float) * 2u;
    workContours = (PainterPathFillContour*)XMalloc_Hybrid(viewBytes);
    crossings = (XPainterFillCrossing*)XMalloc_Hybrid(crossingBytes);
    spans = (float*)XMalloc_Hybrid(spanBytes);
    mappedXs = (float*)XMalloc_Hybrid(pointBytes);
    counts = (unsigned*)XMalloc_Hybrid((size_t)width * sizeof(*counts));
    if (!workContours || !crossings || !spans || !mappedXs || !counts)
        goto fail;
    mappedYs = mappedXs + totalPoints;
    {
        float* writeXs = mappedXs;
        float* writeYs = mappedYs;
        for (c = 0; c < contourCount; ++c)
        {
            const PainterPathFillContour* source = &contours[c];
            PainterPathFillContour* target = &workContours[c];
            target->m_count = source->m_count;
            target->m_closed = source->m_closed;
            target->m_xs = writeXs;
            target->m_ys = writeYs;
            for (i = 0; i < source->m_count; ++i)
            {
                float x = source->m_xs[i] + offsetX;
                float y = source->m_ys[i] + offsetY;
                if (!isfinite(x) || !isfinite(y))
                {
                    goto fail;
                }
                writeXs[i] = x;
                writeYs[i] = y;
                if (!haveBounds)
                {
                    minY = maxY = y;
                    haveBounds = true;
                }
                else
                {
                    if (y < minY) minY = y;
                    if (y > maxY) maxY = y;
                }
            }
            writeXs += source->m_count;
            writeYs += source->m_count;
        }
    }
    if (!haveBounds || !painterSpanPixelRange(minY - 0.5f, maxY + 0.5f,
                                              &y0, &y1))
        goto done;
    if (y0 < 0) y0 = 0;
    if (y1 >= height) y1 = height - 1;
    for (py = y0; py <= y1; ++py)
    {
        int sub;
        int pxFirst = width;
        int pxLast = -1;
        XMemset(counts, 0, (size_t)width * sizeof(*counts));
        for (sub = 0; sub < subdiv; ++sub)
        {
            float yc = (float)py + ((float)sub + 0.5f) / (float)subdiv -
                       0.5f;
            int crossingCount = 0;
            int j;
            for (c = 0; c < contourCount; ++c)
            {
                const PainterPathFillContour* contour = &workContours[c];
                if (contour->m_count < 2)
                    continue;
                for (j = 0; j < contour->m_count; ++j)
                {
                    int k = (j + 1) % contour->m_count;
                    float ay = contour->m_ys[j];
                    float by = contour->m_ys[k];
                    if ((ay <= yc && by > yc) || (by <= yc && ay > yc))
                    {
                        float t = (yc - ay) / (by - ay);
                        crossings[crossingCount].m_x =
                            contour->m_xs[j] + t *
                            (contour->m_xs[k] - contour->m_xs[j]);
                        crossings[crossingCount].m_direction =
                            by > ay ? 1 : -1;
                        ++crossingCount;
                    }
                }
            }
            if (crossingCount < 2)
                continue;
            for (j = 1; j < crossingCount; ++j)
            {
                XPainterFillCrossing key = crossings[j];
                int k = j - 1;
                while (k >= 0 && crossings[k].m_x > key.m_x)
                {
                    crossings[k + 1] = crossings[k];
                    --k;
                }
                crossings[k + 1] = key;
            }
            {
                int spanCount = painterBuildFillSpans(crossings,
                                                      crossingCount,
                                                      fillRule,
                                                      spans);
                for (j = 0; j + 1 < spanCount; j += 2)
                {
                    int spanFirst;
                    int spanLast;
                    int px;
                    if (!painterSpanPixelRangeHalfOpen(spans[j],
                                                       spans[j + 1],
                                                       &spanFirst, &spanLast))
                        continue;
                    if (spanFirst < 0) spanFirst = 0;
                    if (spanLast >= width) spanLast = width - 1;
                    if (spanFirst < pxFirst) pxFirst = spanFirst;
                    if (spanLast > pxLast) pxLast = spanLast;
                    for (px = spanFirst; px <= spanLast; ++px)
                    {
                        /* 像素 px 覆盖 [px-0.5, px+0.5)：统计落入填充
                           区间的列子采样点（行方向覆盖率由子扫描线
                           数量天然计入）。 */
                        for (i = 0; i < subdiv; ++i)
                        {
                            float sx = (float)px - 0.5f +
                                       ((float)i + 0.5f) / (float)subdiv;
                            if (sx >= spans[j] && sx < spans[j + 1])
                                ++counts[px];
                        }
                    }                }
            }
        }
        if (pxLast >= pxFirst)
        {
            unsigned scale = (unsigned)(subdiv * subdiv);
            for (i = pxFirst; i <= pxLast; ++i)
            {
                unsigned coverage = counts[i];
                if (coverage == 0u) continue;
                if (coverage >= scale) alpha[py * width + i] = 255u;
                else alpha[py * width + i] =
                    (uint8_t)(coverage * 255u / scale);
            }
        }
    }

done:
    XFree_Hybrid(counts);
    XFree_Hybrid(mappedXs);
    XFree_Hybrid(workContours);
    XFree_Hybrid(crossings);
    XFree_Hybrid(spans);
    return true;
fail:
    XFree_Hybrid(counts);
    XFree_Hybrid(mappedXs);
    XFree_Hybrid(workContours);
    XFree_Hybrid(crossings);
    XFree_Hybrid(spans);
    return false;
}
#endif /* XPAINTER_PATH_ON */

#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
/* ========== 精确路径裁剪：覆盖掩码（B4） ==========
 * 对标 Qt raster 引擎的位图裁剪（QPainterPath 裁剪在设置时以当时变换
 * 光栅化为设备空间位图掩码，后续变换不回溯影响裁剪；绘制时掩码与
 * clipRect/clipRegion/systemClip 做与运算）。掩码按
 * (m_state.m_clipPathSerial, 目标图像) 惰性重建：save()/restore() 切换
 * 状态后版本号失配自动重建，未设置路径的绘制只多一次布尔判定。 */

static bool painterPathBuildContours(const XPainterPath* path, float offsetX,
                                     float offsetY,
                                     PainterPathFillContour** outContours,
                                     int* outCount, int* outCapacity);
static void painterPathFillContoursFree(PainterPathFillContour** contours,
                                        int* count, int* capacity);

/**
 * @brief      判断精确路径裁剪当前是否生效。
 * @details    m_hasClipPath 须与 m_hasClip 同真：setClipping(false)/NoClip
 *             关闭裁剪时路径掩码一并失效（对标 QPainter::setClipping）。
 */
static bool painterClipPathActive(const XPainter* self)
{
    return self && self->m_state.m_hasClip && self->m_state.m_hasClipPath;
}

/** @brief 释放路径覆盖掩码缓存（保留版本号计数器）。 */
static void painterClipMaskCacheReset(XPainter* self)
{
    if (!self) return;
    if (self->m_clipMaskData)
    {
        XFree_System(self->m_clipMaskData);
        self->m_clipMaskData = NULL;
    }
    self->m_clipMaskImage = NULL;
    self->m_clipMaskWidth = 0;
    self->m_clipMaskHeight = 0;
    self->m_clipMaskLeft = 0;
    self->m_clipMaskTop = 0;
}

/**
 * @brief      惰性重建路径覆盖掩码（键：路径版本号 + 目标图像）。
 * @details    路径按 m_clipPathTransform（设置时的有效变换快照）映射到
 *             设备坐标，经既有 4x4 面积子采样覆盖光栅化生成 8 位灰度
 *             掩码（AA 边界与形状填充 AA 同源口径）。坐标约定：掩码
 *             像素 (i,j) 覆盖设备像素 (left+i, top+j)，故传入光栅器的
 *             偏移为 -(left+0.5)（覆盖光栅器以整数坐标为像素中心）。
 *             构建失败时缓存零尺寸掩码：失败闭合（绝不画出路径之外的
 *             内容，与表面裁剪不可逃逸口径一致），且不反复重试。
 * @return     true 掩码可用（查询 m_clipMaskData/Width/Height）；
 *             false 当前未启用路径裁剪。
 */
static bool painterClipMaskEnsure(XPainter* self)
{
    XPainterState* state;
    PainterPathFillContour* contours = NULL;
    int contourCount = 0;
    int contourCapacity = 0;
    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
    bool haveBounds = false;
    int left;
    int top;
    int width;
    int height;
    int c;
    int i;
    int imageWidth = 0;
    int imageHeight = 0;
    uint8_t* alpha;
    if (!self) return false;
    state = &self->m_state;
    if (!state->m_hasClipPath || !state->m_clipPath) return false;
    if (self->m_clipMaskSerial == state->m_clipPathSerial &&
        self->m_clipMaskImage == self->m_image)
        return true; /* 缓存命中（含失败闭合的零尺寸掩码）。 */
    painterClipMaskCacheReset(self);
    /* 先记版本号：构建失败也缓存零尺寸掩码，避免逐像素反复重试。 */
    self->m_clipMaskSerial = state->m_clipPathSerial;
    self->m_clipMaskImage = self->m_image;
    if (self->m_image)
    {
        imageWidth = XImage_width(self->m_image);
        imageHeight = XImage_height(self->m_image);
    }
    if (!painterPathBuildContours(state->m_clipPath, 0.0f, 0.0f,
                                  &contours, &contourCount, &contourCapacity))
        return true; /* 展平失败：空掩码，全部拒绝。 */
    for (c = 0; c < contourCount; ++c)
    {
        const PainterPathFillContour* contour = &contours[c];
        for (i = 0; i < contour->m_count; ++i)
        {
            float dx;
            float dy;
            /* 路径元素在 setClipPath 时已验证可映射；此处快照变换重放
               同一映射。非有限/超大坐标按失败闭合处理。 */
            if (!painterMapPoint(&state->m_clipPathTransform,
                                 contour->m_xs[i], contour->m_ys[i],
                                 &dx, &dy) ||
                !isfinite(dx) || !isfinite(dy) ||
                dx < -1.0e9f || dx > 1.0e9f || dy < -1.0e9f || dy > 1.0e9f)
            {
                painterPathFillContoursFree(&contours, &contourCount,
                                            &contourCapacity);
                return true;
            }
            if (!haveBounds)
            {
                minX = maxX = dx;
                minY = maxY = dy;
                haveBounds = true;
            }
            else
            {
                if (dx < minX) minX = dx;
                if (dx > maxX) maxX = dx;
                if (dy < minY) minY = dy;
                if (dy > maxY) maxY = dy;
            }
        }
    }
    if (!haveBounds)
    {
        painterPathFillContoursFree(&contours, &contourCount,
                                    &contourCapacity);
        return true;
    }
    left = painter8x16FloorInt(minX);
    top = painter8x16FloorInt(minY);
    width = painter8x16CeilInt(maxX) - left;
    height = painter8x16CeilInt(maxY) - top;
    /* 收缩到目标图像范围：掩码查询只发生在图像像素上，越小越省内存。 */
    if (left < 0) { width += left; left = 0; }
    if (top < 0) { height += top; top = 0; }
    if (imageWidth > 0 && left + width > imageWidth)
        width = imageWidth - left;
    if (imageHeight > 0 && top + height > imageHeight)
        height = imageHeight - top;
    if (width <= 0 || height <= 0)
    {
        painterPathFillContoursFree(&contours, &contourCount,
                                    &contourCapacity);
        return true; /* 与目标不相交：空掩码。 */
    }
    if ((size_t)width > ((size_t)-1) / (size_t)height)
    {
        painterPathFillContoursFree(&contours, &contourCount,
                                    &contourCapacity);
        return true; /* 尺寸溢出守卫：掩码不可分配。 */
    }
    alpha = (uint8_t*)XMalloc_System((size_t)width * (size_t)height);
    if (!alpha)
    {
        painterPathFillContoursFree(&contours, &contourCount,
                                    &contourCapacity);
        return true;
    }
    XMemset(alpha, 0, (size_t)width * (size_t)height);
    /* 复用既有 AA 填充的 4x4 面积子采样覆盖光栅化：掩码边界与形状
       AA 同一覆盖率口径。偏移 -(left+0.5)：覆盖光栅器以整数坐标为
       像素中心，掩码像素 (i,j) 须对齐设备像素 (left+i, top+j)。
       填充规则取所设路径的 fillRule（对标 Qt raster 引擎裁剪掩码按
       路径 fillRule 光栅化）：此前恒 OddEven，setClipPath 以
       WindingFill 路径裁剪时内部交叉区被误裁成空洞，与 AA/GPU 填充
       同根因，一并修正。 */
    if (!painterGlyphContoursAlphaCoverage(
            contours, contourCount,
            -(float)left - 0.5f, -(float)top - 0.5f,
            alpha, width, height, 4,
            XPainterPath_fillRule(state->m_clipPath)))
    {
        painterPathFillContoursFree(&contours, &contourCount,
                                    &contourCapacity);
        XFree_System(alpha);
        return true; /* 光栅化失败：空掩码，失败闭合。 */
    }
    painterPathFillContoursFree(&contours, &contourCount, &contourCapacity);
    self->m_clipMaskData = alpha;
    self->m_clipMaskWidth = width;
    self->m_clipMaskHeight = height;
    self->m_clipMaskLeft = left;
    self->m_clipMaskTop = top;
    return true;
}

/**
 * @brief      查询设备像素 (x,y) 的路径覆盖掩码值（0~255）。
 * @return     掩码覆盖；0 表示拒绝写入。未启用路径裁剪时返回 255。
 */
static uint8_t painterClipMaskCoverageAt(XPainter* self, int x, int y)
{
    int mx;
    int my;
    if (!self) return 255u;
    if (!painterClipMaskEnsure(self)) return 255u;
    if (!self->m_clipMaskData || self->m_clipMaskWidth <= 0 ||
        self->m_clipMaskHeight <= 0)
        return 0u; /* 失败闭合：构建失败/空路径时不写出裁剪。 */
    mx = x - self->m_clipMaskLeft;
    my = y - self->m_clipMaskTop;
    if (mx < 0 || my < 0 || mx >= self->m_clipMaskWidth ||
        my >= self->m_clipMaskHeight)
        return 0u;
    return self->m_clipMaskData[(size_t)my * (size_t)self->m_clipMaskWidth +
                                (size_t)mx];
}
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */

/**
 * @brief      计算圆弧上若干采样点。
 * @param cx/cy/rx/ry 椭圆中心与半径。
 * @param startA 起始角（弧度，0 度位于 3 点钟方向，正角度逆时针）。
 * @param spanA  跨度角（弧度，可负；在设备坐标中需反转 Y 轴）。
 * @param maxPts 最多采样点数。
 * @param xs/ys  输出坐标数组。
 * @param outN   输出实际点数。
 */
static void painterArcPoints(float cx, float cy, float rx, float ry,
                             float startA, float spanA, int maxPts,
                             float* xs, float* ys, int* outN)
{
    int count;
    int i;
    if (maxPts < 2) maxPts = 2;
    count = maxPts;
    for (i = 0; i < count + 1; ++i)
    {
        float t = (float)i / (float)count;
        float a = startA + spanA * t;
        xs[i] = cx + rx * cosf(a);
        /* Qt 的角度约定以数学坐标为准，设备 Y 轴向下时反转正弦项，
           使正跨度从 3 点钟方向沿逆时针方向经过 12 点钟方向。 */
        ys[i] = cy - ry * sinf(a);
    }
    if (outN) *outN = count + 1;
}

/** @brief 椭圆外接矩形 → 中心/半径。 */
static void painterEllipseParams(const XRect* rect, float* cx, float* cy,
                                 float* rx, float* ry)
{
    *cx = (float)rect->x + (float)rect->width * 0.5f;
    *cy = (float)rect->y + (float)rect->height * 0.5f;
    *rx = (float)rect->width * 0.5f;
    *ry = (float)rect->height * 0.5f;
}

/**
 * @brief      将圆弧跨度限制为 Qt 路径引擎支持的一整圆范围。
 * @param spanAngle 输入的跨度，单位为十六分之一度。
 * @return       限制到 [-5760, 5760] 后的跨度。
 *
 * Qt 6.8 的 qt_curves_for_arc() 在生成贝塞尔曲线前会把超过一整圆的
 * sweepLength 截断为正负 360 度。XPainter 的图像后端使用折线近似路径，
 * 因此也必须先截断，否则大跨度会重复描边，尤其会改变虚线画笔的相位。
 * 便携 shape 回调仍接收原始 opcode 参数，由回调自行决定其协议语义。
 */
static int painterClampArcSpan(int spanAngle)
{
    const int fullCircle = 360 * 16;
    if (spanAngle > fullCircle) return fullCircle;
    if (spanAngle < -fullCircle) return -fullCircle;
    return spanAngle;
}
#endif /* XPAINTER_POLYGON_ON || XPAINTER_SHAPE_ON || XPAINTER_PATH_ON */

/* ========== XPainter 公开 API ========== */

/**
 * @brief      把绘制器状态复位为 Qt 默认值（对标 QPainter::begin 的状态重置）。
 * @details    QPainter::begin() 绑定设备时新建 QPainterState 并调用
 *             QPainterState::init()（qpainter.cpp:1730-1731 + 7403-7429），
 *             逐项复位 pen/brush/font/clipRegion/clipPath/transform/
 *             renderHints/opacity/composition_mode；本实现此前 begin()
 *             只挂后端回调、从不复位状态（painterDefaultState 仅在
 *             init/end 两处被调用）。复位前先释放旧状态持有的资源
 *             （字体串、裁剪区域、裁剪路径与路径掩码缓存），释放序列
 *             与 XPainter_end 一致，避免复位造成重复释放或泄漏。
 */
static void painterResetStateToDefault(XPainter* self)
{
    if (!self) return;
    XClassDeinit((XClass*)&self->m_state.m_font);
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
    XRegion_deinit(&self->m_state.m_clipRegion);
#endif /* XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON */
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
    painterClipPathStateClear(&self->m_state);
    painterClipMaskCacheReset(self);
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
    painterDefaultState(&self->m_state);
}

void XPainter_init(XPainter* self, void* userData)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    self->m_userData = userData;
    painterDefaultState(&self->m_state);
    self->m_replaying = false;
    self->m_initialized = true;
}

void XPainter_deinit(XPainter* self)
{
    if (!self) return;
    if (!self->m_initialized) return;
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    /* deinit() is allowed without an explicit end(); close an active GPU
       frame before releasing the painter state so the shared context is not
       left current or detached from its target image. */
    if (self->m_gpuActive)
        painterGpuEndFrame(self);
    self->m_gpuBackend = NULL;
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
    /* 对象即将销毁，无需调用 end() 重建一次默认状态。 */
    painterStateStackRelease(self);
    XClassDeinit((XClass*)&self->m_state.m_font);
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
    XRegion_deinit(&self->m_state.m_clipRegion);
#endif /* XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON */
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
    painterClipPathStateClear(&self->m_state);
    painterClipMaskCacheReset(self);
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
    XMemset(self, 0, sizeof(*self));
    self->m_userData = NULL;
}

bool XPainter_begin_image(XPainter* self, XImage* image)
{
    if (!self || !self->m_initialized || !image || XImage_isNull(image)) return false;
    /* QPainter::begin() 拒绝在同一绘制器已激活时再次绑定设备，并保持
       原有设备与状态不变；调用方应先显式 end()。
       对标 Qt 6.8 qpainter.cpp:1686-1689：Qt 走 qWarning("QPainter::begin:
       Painter already active") 后 return false，本实现此前静默返回，
       调用方无从得知「重复绑定被拒」。 */
    if (self->m_deviceKind != XPainterDevice_None)
    {
        XPrintf("[XPainter] QPainter::begin: Painter already active\n");
        return false;
    }
    /* 对标 QPainter::begin()：绑定设备时把绘制状态复位为默认值
       （QPainterState::init，qpainter.cpp:7403-7429）。 */
    painterResetStateToDefault(self);
    self->m_image = image;
    self->m_deviceKind = XPainterDevice_Image;
    /* DPR 基础变换载入：从目标图像元数据读（Qt 口径=QBackingStore 给
       绘制设备挂 devicePixelRatio，QPainter::begin 经 updateMatrix 折入；
       见 qpainter.cpp:227-231/639 与 qbackingstore.cpp:133-148）。
       XBackingStore_paintImage 挂载、render/grab 重定向快照图 dpr=1
       自动走逻辑渲染。非法值（<=0/非有限）回 1.0 兜底。 */
    {
        float imageDpr = XImage_devicePixelRatio(image);
        self->m_state.m_devicePixelRatio =
            (isfinite((double)imageDpr) && imageDpr > 0.0f) ? imageDpr
                                                            : 1.0f;
    }
    self->m_drawLine = painterRaster_drawLine;
    self->m_fillRect = painterRaster_fillRect;
    self->m_drawImage = painterRaster_drawImage;
    self->m_save = painterRaster_save;
    self->m_restore = painterRaster_restore;
#if XPAINTER_SHAPE_ON
    self->m_drawShape = NULL;
#endif
#if XPAINTER_POLYGON_ON
    self->m_drawPolyline = NULL;
    self->m_drawPolygon = NULL;
    self->m_drawPoints = NULL;
#endif
#if XPAINTER_PATH_ON
    self->m_drawPath = NULL;
#endif
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    /* GPU 光栅后端：优先使用「当前窗口直通会话」（XWidget_repaint 在绘制前
       经 XGpuRenderBackend_acquireForWindow 设置，帧末 presentToWindow 直通
       上屏）；无窗口（离屏控件/测试）回退进程级离屏会话（阶段 1 readback）。
       任一失败都保持软件。 */
    self->m_gpuBackend = NULL;
    self->m_gpuActive = false;
#if XPAINTER_CLIP_ON
    /* 继承表面裁剪为初始 painter 裁剪（begin 时变换为恒等，表面坐标
       即设备像素坐标）：paintTree 按脏区设置，控件未自行裁剪时所有
       像素写入自动限幅在脏区内（对标 Qt 绘制引擎 systemClip）。 */
    if (g_surfaceClipActive) {
        static int p4On2 = -1;
        if (p4On2 < 0) {
            const char* v = XSystem_environment("XGPU_P4LOG");
            p4On2 = v && *v && !(v[0] == '0' && v[1] == 0) ? 1 : 0;
        }
        if (p4On2)
            XPrintf("P4[sclip] active=%d imgMatch=%d rect=%d,%d %dx%d\n",
                    g_surfaceClipActive ? 1 : 0,
                    (image == g_surfaceClipImage) ? 1 : 0,
                    g_surfaceClipRect.x, g_surfaceClipRect.y,
                    g_surfaceClipRect.width, g_surfaceClipRect.height);
    }
    if (g_surfaceClipActive && image == g_surfaceClipImage)
    {
        self->m_state.m_hasClip = true;
        self->m_state.m_hasClipRect = true;
        self->m_state.m_clipRect = g_surfaceClipRect;
        self->m_state.m_clipOperation = XPainterClipOperation_ReplaceClip;
#if XPAINTER_CLIP_REGION_ON
        XRegion_clear(&self->m_state.m_clipRegion);
        XRegion_addRect(&self->m_state.m_clipRegion, &g_surfaceClipRect);
#endif
    }
#endif /* XPAINTER_CLIP_ON */
    /* [xvkl-begin]/painter 侧逐分支秒表（XGPU_VK_BEGIN_PROF=1）：
       acq=会话获取（current+尺寸判定+sessionAcquire）、bflush=批防御
       冲刷、chain=beginFrameImage 驱动 begin 链（clear 子腿=透明记账
       整幅 fillRect）、nested/soft/fail=分支命中计数。统计全为本函数
       内 static，3s 窗口输出 [xp-begin] 行。慢 begin 自动降级阈值
       （XGPU_VK_BEGIN_SLOW_MS，默认 10ms——2026-09-28 第 7 轮按统筹
       「双峰触发条件阈值化处置」指令转正默认：begin_image 双峰
       25.6ms（慢）/2ms（快），阈值取两者中位即完全隔离；第 7 轮
       wprof paint 总 83.5ms（较上轮 57ms +46%）即慢峰回潮实证）：
       任一 begin_image GPU 链单次超阈值即计入 streak（函数级共享，
       环境级慢对全体 painter 生效）。
       [2026-12-07 体检三订正] 超阈值 streak 现仅作 [xp-begin] **观测
       记账**，不再触发「后续 begin_image 直接走软件」的跳闸——跳闸
       应用点（begin 段门里的 !bpSkipGpu 条款）已随 swap 不可达终案
       （驱动层降级渲染、GPU 模式不落软件光栅）一并移除；每 5s 重试/
       达标清零等描述同样失效，streak 窗口只在 bpSkip 计数里可见。
       【第 8 轮海森堡警报（统筹实测）】XGPU_VK_BEGIN_PROF/STAGE_PROF/
       W_FRAME_PROF/PAINTER_PROF/PROF 五探针同开 → present 约 7 帧
       后失效进入自由空转（fps 8400-8890，bench 实测 28.2）——归因
       运行最多单开或二开（XGPU_VK_BEGIN_PROF+STAGE_PROF+PAINTER_PROF
       存活组合已验证），三开以上 present 失效机制未明，数据一律作废。 */
    static int bpOn = -1;
    static int64_t bpLastPrint = 0;
    static int32_t bpSlowMs = -1;
    static uint32_t bpSlowStreak = 0;
    static int64_t bpLastRetry = 0;
    static uint32_t bpSkip = 0;
    static uint32_t bpN = 0;
    static uint32_t bpNested = 0;
    static uint32_t bpSoft = 0;
    static uint32_t bpFail = 0;
    static uint64_t bpTotNs = 0;
    static uint64_t bpAcqNs = 0;
    static uint64_t bpBfNs = 0;
    static uint64_t bpChainNs = 0;
    static uint64_t bpClearNs = 0;
    uint64_t bpT0;
    uint64_t bpSegT0;
    uint64_t bpSegEnd = 0;
    int bpSkipGpu = 0;
    /* 帧级原子降级门（统筹警报 R8 修正）：仅当本帧尚无开启的 GPU 帧
       （depth==0 且无活动会话，即本 painter 是本帧首个可 GPU 的
       painter）时才允许降级/计 streak——一旦降级，同帧后续 painter 因
       depth/身份保持亦全部软件，帧内通道纯一；混合帧（部分 painter
       GPU、部分软件）会让 readbackRect 用 FBO 旧内容覆盖软件 painter
       已画的 paintImage 区域，产生"显示不全"。非帧首（嵌套/已开启/
       切换目标）不降级不计 streak，保持原通道。 */
    /* [P4-a 逐窗会话 2026-11-25] gpu 解析提前到门前；门按目标 backend：
       「该 backend 帧表条目 depth==0」。current()==NULL（离屏候选）时
       门=「帧表无任何 windowMode 条目开帧」（与 M8 门协同保留进程级
       保守语义）。依据：混合通道污染是 per-session 的（readbackRect 读
       的是本窗 FBO），全局门会让嵌套弹层帧永远拿不到慢 begin 降级保护
       ；per-backend 既保原目的又允许弹层帧自治。 */
    XGpuRenderBackend* gpu = XGpuRenderBackend_current();
    XPainterGpuFrameSlot* bpSlot = xpainter_frame_slot(gpu);
    int bpDoorOk = gpu ? (bpSlot == NULL || bpSlot->depth == 0)
                       : !xpainter_frame_any_window_mode_open();
    if (bpOn < 0)
    {
        const char* bpV = XSystem_environment("XGPU_VK_BEGIN_PROF");
        bpOn = bpV && *bpV && !(bpV[0] == '0' && bpV[1] == 0) ? 1 : 0;
            /* 慢 begin 观测阈值（XGPU_VK_BEGIN_SLOW_MS，默认
               10——第 7 轮按统筹「双峰阈值化处置」指令转正默认；
               =0 关观测）：begin_image GPU 链单次超阈值（毫秒）
               即计入 streak（函数级共享，环境级慢对全体 painter
               生效），达标（<阈值）清零。
               [2026-12-07 订正] 旧文「超阈值后续 begin 直接走软件/
               每 5s 放行一帧重试」已失效——跳闸消费点（begin 段门
               的 !bpSkipGpu 条款）随 swap 不可达终案移除，streak 仅
               作 [xp-begin] 观测记账（下方 5s 复测块只置 bpSkipGpu
               供 bpSlowStreak 判定处跳过复测），不再路由任何软件
               光栅。[2026-12-08 体检十六] 原注「:9890/:10106」两处
               行号已随本函数多轮增补漂移失准，改为按块名指位。 */
            {
                const char* bs = XSystem_environment("XGPU_VK_BEGIN_SLOW_MS");
                bpSlowMs = 10;
                if (bs && *bs)
                {
                    int ms = (int)XStrtol(bs, NULL, 10);
                    if (ms < 0) ms = 0;
                    bpSlowMs = (int32_t)ms;
                }
            }
    }
    if (bpSlowMs > 0 && bpSlowStreak > 0 && bpDoorOk)
    {
        int64_t bpNow = xpainter_prof_now_ns();
        if (bpNow - bpLastRetry >= 5000000000LL)
        {
            bpLastRetry = bpNow; /* 每 5s 放行一帧参与 streak 复测（观测，
                                    达标即在下方 bpSlowStreak 判定处清零）。 */
        }
        else
        {
            /* [2026-12-07 订正] 置位后已无跳闸消费点（begin 段门不再读
               bpSkipGpu，见上方慢 begin 订正）——仅进 bpSkip 观测计数。 */
            bpSkipGpu = 1;
            bpSkip += 1;
        }
    }
    /* [P1 2026-11-25] 门读降级：经兼容壳 frameDegraded()（粘性最近值，
       step 2 起与会话写轨同写同步——fallback 走 setSessionDegraded 亦
       更新粘性）。「栈顶会话字段」的字段级读取需 backend 提供 getter
       （跨出本步文件面，未加）；粘性在写轨上与会话字段同源，嵌套弹层
       残留方向保守（多走软件、像素正确），acquire/收口即清。
       [2026-12-07 回退] 一度尝试在此加 activeAcquireStalled 门（stall
       时整帧走软件）——实测两个回归：最大化丢自绘标题栏、常态帧不
       更新（软件腿的绘制树/提交链与标题栏绘制不兼容）。已移除的
       「呈现限频闸」方案同样不成立（5FPS 限频实测更糟）。
       [2026-12-07 终案=驱动层降级渲染] stall 粘性期 begin_frame 整帧
       渲染进快照图（XGpuRenderDriver_vulkan.c 的 m_swapUnreachable/
       m_degradedFrame），绘制腿不再每帧赌 acquire；present 走既有
       readback。仍是 GPU 全管线绘制（控件树+标题栏齐全）。
       [2026-12-07 注释订正] 「painter 门零改动」原句与本文件实态相反：
       本轮已把下方 begin 段门（requested()/!frameDegraded()/!bpSkipGpu/
       尺寸四条款）整条移除（见上方体检三订正注）——degraded 不再路由
       软件光栅正是终案前提；现指「不再**另设** stall 闸」。 */
    {
        /* begin 段：会话获取/帧复用判定/beginFrame/暂存画布整幅清零
           （keep-open 复用分支的整幅清零现为内联 XImage_fillRect——
           xgpu_batch_canvas_clear_all 包装已删（见 xgpu_batch_canvas_
           clear_rows 尾部死码清理注），且缺省口径下两处清零分别受
           XGPU_CANVAS_BEGIN_CLEAR 与透明记账门控，常态帧不再逐
           painter 付整幅 memset，「每 painter 重复做可缓存工作」
           的头号结构性候选）。 */
        bpT0 = bpOn ? xpainter_prof_now_ns() : 0;
        bpSegT0 = bpT0;
        uint64_t profT0 = xpainter_prof_requested()
                              ? xpainter_prof_now_ns() : 0;
        if (gpu &&
            (XGpuRenderBackend_width(gpu) != XImage_width(image) ||
             XGpuRenderBackend_height(gpu) != XImage_height(image)))
        {
            /* 会话渲染缓冲与目标图像尺寸不一致（典型：控件内容缓存离屏
               图）。缓存内容绝不能借窗口 FBO 绘制：窗口模式帧末不回读，
               缓存图会保持空白且字形以缓存局部坐标错位叠加进窗口画面。
               此类绘制器保持软件，缓存结果由主设备绘制器经 drawImage
               GPU 快速路径整体上传。 */
            gpu = NULL;
            /* [M8 2026-11-22] 窗口帧进行中不得再 acquire 离屏会话：
               此前尺寸不符落到 painterGpuSessionAcquire，离屏会话尺寸
               不符就销毁重建——Vulkan 建会话实测 **76ms/次**（性能浮层
               内容缓存每帧一次：XGPU_PAINTER_PROF begin=18/5s =
               1373ms，占整帧 ~27%）；而且窗口帧的渲染通道/命令缓冲与
               第二个上下文不可混用。按上面注释原意保持软件光栅。
               离屏独立绘制（单测/parity）没有活动窗口帧，照旧走离屏
               会话。诊断回退 XGPU_OFFSCREEN_IN_FRAME=1 恢复旧行为。 */
            {
                static int offscreenInFrame = -1;
                if (offscreenInFrame < 0)
                {
                    const char* v =
                        XSystem_environment("XGPU_OFFSCREEN_IN_FRAME");
                    offscreenInFrame = (v && *v &&
                                        !(v[0] == '0' && v[1] == 0)) ? 1 : 0;
                }
                if (!offscreenInFrame && xpainter_frame_any_window_mode_open())
                    gpu = NULL; /* 保持软件，且下面跳过 acquire。 */
                else if (!gpu)
                    gpu = painterGpuSessionAcquire(XImage_width(image),
                                                   XImage_height(image));
            }
        }
        else if (!gpu)
            gpu = painterGpuSessionAcquire(XImage_width(image),
                                           XImage_height(image));
        if (bpT0)
        {
            bpSegEnd = xpainter_prof_now_ns();
            bpAcqNs += bpSegEnd - bpSegT0;
            bpSegT0 = bpSegEnd;
        }
        painterGpuBatchFlush(); /* 批量防御：上一帧异常残留的待定批先落地。 */
        if (bpT0)
        {
            bpSegEnd = xpainter_prof_now_ns();
            bpBfNs += bpSegEnd - bpSegT0;
            bpSegT0 = bpSegEnd;
        }
        XPainterGpuFrameSlot* frameSlot =
            gpu ? xpainter_frame_slot(gpu) : NULL;
        if (gpu && frameSlot && frameSlot->depth > 0 &&
            frameSlot->image == image)
        {
            /* 嵌套 painter（同会话同目标图像）：帧已开启，跳过重复
               beginFrameImage——软件路径每控件 painter 零成本的设计在
               GPU 直通下放大为每帧 ~45 对 FBO 绑定+状态复位+离屏重复
               上传（框架级主开销，2026-09-24 嵌套帧改造）。 */
            self->m_gpuBackend = gpu;
            self->m_gpuActive = true;
            g_xgpuRenderSessionInUse =
                !XGpuRenderBackend_isWindowMode(gpu);
            ++frameSlot->depth;
            /* keep-open：画布清洁职责已移至冲刷点（clear_rows 外扩
               ±8px 逸出带，夜六）——begin 段不再整幅 memset。原每
               painter begin 一次 1.92MB fillRect 是 begin 段 0.43ms
               的主体（XGPU_PAINTER_PROF 实测占增量帧 ~80%）；逸出
               脏区±8px 的写入残留属脏区记账缺陷类，XGPU_CANVAS_
               BEGIN_CLEAR=1 诊断开关恢复 begin 段整幅清零安全网。 */
            if (xgpu_frame_keepopen_requested() &&
                xgpu_canvas_begin_clear_requested() &&
                g_gpuBatchCanvasInited)
            {
                XImage_fillRect(&g_gpuBatchCanvas, NULL, 0u);
                g_gpuBatchCanvasTransparent = true;
                g_gpuBatchHasDirty = false;
                g_gpuBatchDirty.x = 0;
                g_gpuBatchDirty.y = 0;
                g_gpuBatchDirty.width = 0;
                g_gpuBatchDirty.height = 0;
            }
            if (bpT0) bpNested += 1;
        }
        else if (gpu)
        {
            uint64_t bpChainT0 = bpT0 ? xpainter_prof_now_ns() : 0;
            if (!XGpuRenderBackend_beginFrameImage(gpu, image))
            {
                if (bpChainT0)
                {
                    bpSegEnd = xpainter_prof_now_ns();
                    bpChainNs += bpSegEnd - bpChainT0;
                }
                bpFail += 1;
            }
            else
            {
            if (bpChainT0)
            {
                bpSegEnd = xpainter_prof_now_ns();
                bpChainNs += bpSegEnd - bpChainT0;
                bpSegT0 = bpSegEnd;
            }
            self->m_gpuBackend = gpu;
            self->m_gpuActive = true;
            g_xgpuRenderSessionInUse =
                !XGpuRenderBackend_isWindowMode(gpu);
            /* [P4 新帧开启写点 2026-11-25] 表化同型写入：本 backend 条目
               {backend,image,depth=1}。表满（P7）不记账——该会话退化为
               逐 painter 开关帧（end 侧无槽即 endFrame，纯性能，正确性
               不受影响）。 */
            {
                XPainterGpuFrameSlot* newSlot =
                    xpainter_frame_slot_acquire(gpu);
                if (newSlot)
                {
                    newSlot->backend = gpu;
                    newSlot->image = image;
                    newSlot->depth = 1;
                }
            }
            /* 帧真正开启（深度 0→1，每帧一次）：批量暂存画布整幅清零。
               画布跨 painter 复用，冲刷后的清行依赖脏区覆盖全部写入——
               一旦有命令写入逃过脏区记录（字形边缘/内部直写等），残留
               会污染后续同尺寸批的提交（QSS 盒模型中心像素污染实锤，
               2026-09-24）。整幅清零=每帧一次 memset，换取确定性正确。 */
            if (g_gpuBatchCanvasInited &&
                XImage_width(&g_gpuBatchCanvas) == XImage_width(image) &&
                XImage_height(&g_gpuBatchCanvas) == XImage_height(image))
            {
                /* 透明记账跳过（残差削减夜九）：冲刷点行带整宽清（±8px
                   逸出带，夜八转正默认）已恢复画布全透明——记账为真时
                   begin 段整幅 memset 只在重清已透明像素（1.92MB/帧，
                   prof begin=0.45ms 占墙钟 ~70%，XGPU_PAINTER_PROF
                   2026-09-28 三遍中位实测）。像素恒等：清/不清对全透明
                   画布逐位无差。XGPU_BEGIN_CLEAR_SAFE=1 逐位回退本跳过
                   （每帧无条件整幅清零旧行为）；记账失真即残留类污染，
                   与夜八行清同责，回退开关一并覆盖。 */
                if (xgpu_begin_clear_safe_requested() ||
                    !g_gpuBatchCanvasTransparent)
                {
                    uint64_t bpClrT0 = bpT0 ? xpainter_prof_now_ns() : 0;
                    XImage_fillRect(&g_gpuBatchCanvas, NULL, 0u);
                    g_gpuBatchCanvasTransparent = true;
                    if (bpClrT0)
                        bpClearNs += xpainter_prof_now_ns() - bpClrT0;
                }
                g_gpuBatchHasDirty = false;
                g_gpuBatchDirty.x = 0;
                g_gpuBatchDirty.y = 0;
                g_gpuBatchDirty.width = 0;
                g_gpuBatchDirty.height = 0;
            }
            }
            if (bpT0 && !self->m_gpuActive) bpSoft += 1;
            if (xpainter_prof_requested())
            {
                g_xpainterProf.m_beginNs += xpainter_prof_now_ns() - profT0;
                ++g_xpainterProf.m_beginCount;
            }
            if (bpT0)
            {
                uint64_t bpEnd = xpainter_prof_now_ns();
                uint64_t bpCall = bpEnd - bpT0;
                int64_t bpWin;
                bpTotNs += bpCall;
                bpN += 1;
                /* 慢 streak 逐次判定（跳过帧不计入）：超阈值累计、达标
                   （<阈值）清零自动恢复 GPU。仅帧首可降级语境
                   （bpDoorOk）计入——嵌套/切换帧的耗时与本降级语义
                   无关，混入会误触发混合帧。 */
                if (bpSlowMs > 0 && !bpSkipGpu && bpDoorOk)
                {
                    if (bpCall > (uint64_t)bpSlowMs * 1000000ull)
                        bpSlowStreak += 1;
                    else
                        bpSlowStreak = 0;
                }
                if (bpLastPrint == 0)
                    bpLastPrint = bpEnd;
                bpWin = (int64_t)(bpEnd - bpLastPrint);
                if (bpWin >= 3000000000LL)
                {
                    XPrintf(
                            "[xp-begin] n=%-6u tot=%10.3fms acq=%9.3fms "
                            "bflush=%8.3fms chain=%10.3fms clear=%8.3fms "
                            "nested=%-5u soft=%-5u fail=%-4u skip=%-5u\n",
                            bpN, (double)bpTotNs / 1e6,
                            (double)bpAcqNs / 1e6, (double)bpBfNs / 1e6,
                            (double)bpChainNs / 1e6,
                            (double)bpClearNs / 1e6,
                            bpNested, bpSoft, bpFail, bpSkip);
                    bpN = 0;
                    bpNested = 0;
                    bpSoft = 0;
                    bpFail = 0;
                    bpSkip = 0;
                    bpTotNs = 0;
                    bpAcqNs = 0;
                    bpBfNs = 0;
                    bpChainNs = 0;
                    bpClearNs = 0;
                    bpLastPrint = bpEnd;
                }
            }
        }
    }
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
#if XPAINTER_VIEW_TRANSFORM_ON
    painterResetViewTransform(self);
#endif /* XPAINTER_VIEW_TRANSFORM_ON */
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    XGpuRenderBackend_setSyncTarget(self->m_gpuBackend,
                                    self->m_gpuActive ? image : NULL);
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
    return true;
}

bool XPainter_begin_picture(XPainter* self, XPicture* picture)
{
    if (!self || !self->m_initialized || !picture) return false;
    /* 与 begin_image() 一致：活动绘制器不能被隐式切换到另一设备。
       对标 Qt 6.8 qpainter.cpp:1686-1689 的 qWarning 口径。 */
    if (self->m_deviceKind != XPainterDevice_None)
    {
        XPrintf("[XPainter] QPainter::begin: Painter already active\n");
        return false;
    }
    /* 对标 QPainter::begin()：绑定设备时复位绘制状态。 */
    painterResetStateToDefault(self);
    self->m_picture = picture;
    self->m_deviceKind = XPainterDevice_Picture;
    self->m_drawLine = painterRecord_drawLine;
    self->m_fillRect = painterRecord_fillRect;
    self->m_drawImage = painterRecord_drawImage;
    self->m_save = painterRecord_save;
    self->m_restore = painterRecord_restore;
#if XPAINTER_SHAPE_ON
    self->m_drawShape = painterRecord_drawShape;
#endif
#if XPAINTER_POLYGON_ON
    self->m_drawPolyline = painterRecord_drawPolyline;
    self->m_drawPolygon = painterRecord_drawPolygon;
    self->m_drawPoints = painterRecord_drawPoints;
#endif
#if XPAINTER_PATH_ON
    self->m_drawPath = painterRecord_drawPath;
#endif
#if XPAINTER_VIEW_TRANSFORM_ON
    painterResetViewTransform(self);
#endif /* XPAINTER_VIEW_TRANSFORM_ON */
    return true;
}

bool XPainter_begin(XPainter* self, XPaintDevice* device)
{
#if XPAINTDEVICE_ON
    if (!self || !self->m_initialized || !device) return false;
    /* 与 begin_image/begin_picture 同护栏：活动绘制器拒绝隐式换设备。
       对标 Qt 6.8 qpainter.cpp:1686-1689 的 qWarning 口径。 */
    if (self->m_deviceKind != XPainterDevice_None)
    {
        XPrintf("[XPainter] QPainter::begin: Painter already active\n");
        return false;
    }
    /* 设备未开放 begin 泛化（未注册 beginPainter 回调）按不支持拒绝。 */
    if (!device->m_beginPainter) return false;
    /* 装配权交还设备（单一事实源）：设备回调内部调 begin_image/
       begin_picture 完成回调表装配；回调失败（如空图像）时设备侧未
       绑定，本绘制器 m_deviceKind 仍为 None，状态保持不变。 */
    return device->m_beginPainter(device->m_userData, self);
#else
    /* 裁剪口径：PaintDevice 子系统关闭（完整结构体未编译），泛化入口
       恒不支持。 */
    (void)self;
    (void)device;
    return false;
#endif
}

XPainterRasterBackend XPainter_rasterBackend(const XPainter* self)
{
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    return self && self->m_gpuActive ? XPainterRasterBackend_Gpu
                                     : XPainterRasterBackend_Raster;
#else
    (void)self;
    return XPainterRasterBackend_Raster;
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
}

bool XPainter_end(XPainter* self)
{
    bool wasActive;
    if (!self || !self->m_initialized) return false;
    wasActive = self->m_deviceKind != XPainterDevice_None;
    /* GPU 帧收尾：全程 GPU（未降级）时 readback 到绑定 XImage；已降级的
       软件帧无需处理（软件命令已直接写入 m_image）。 */
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    if (self->m_gpuActive)
        painterGpuEndFrame(self);
    self->m_gpuBackend = NULL; /* 进程级会话引用归还，不销毁。 */
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
    /* restore() 会把当前状态的区域容量交换回已弹出的栈槽；释放时
       必须遍历整个已初始化容量，而不是只遍历活动深度。 */
    painterStateStackRelease(self);
    XClassDeinit((XClass*)&self->m_state.m_font);
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
    XRegion_deinit(&self->m_state.m_clipRegion);
#endif /* XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON */
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
    painterClipPathStateClear(&self->m_state);
    painterClipMaskCacheReset(self);
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
    self->m_deviceKind = XPainterDevice_None;
    self->m_image = NULL;
    self->m_picture = NULL;
    self->m_drawLine = NULL;
    self->m_fillRect = NULL;
    self->m_drawImage = NULL;
    self->m_save = NULL;
    self->m_restore = NULL;
#if XPAINTER_SHAPE_ON
    self->m_drawShape = NULL;
#endif
#if XPAINTER_POLYGON_ON
    self->m_drawPolyline = NULL;
    self->m_drawPolygon = NULL;
    self->m_drawPoints = NULL;
#endif
#if XPAINTER_PATH_ON
    self->m_drawPath = NULL;
#endif
    self->m_replaying = false;
    painterDefaultState(&self->m_state);
    /* defaultState 创建了新字体（含 XString）：end 后不再有持有者，
       释放避免泄漏（下次 begin 时状态会被重建）。 */
    XClassDeinit((XClass*)&self->m_state.m_font);
    return wasActive;
}

bool XPainter_isActive(const XPainter* self)
{
    return self && self->m_deviceKind != XPainterDevice_None;
}

void* XPainter_device(const XPainter* self)
{
    if (!self) return NULL;
    if (self->m_deviceKind == XPainterDevice_Image) return self->m_image;
    if (self->m_deviceKind == XPainterDevice_Picture) return self->m_picture;
    return NULL;
}

float XPainter_devicePixelRatio(const XPainter* self)
{
    /* 对标 QPaintDevice::devicePixelRatio（Qt 里由绘制设备承载；XGui 在
       begin_image 时从 XImage 元数据读入状态，末端折进设备变换）。 */
    if (!self || self->m_deviceKind == XPainterDevice_None) return 1.0f;
    if (!(self->m_state.m_devicePixelRatio > 0.0f)) return 1.0f;
    return self->m_state.m_devicePixelRatio;
}

bool XPainter_drawLine(XPainter* self, int x1, int y1, int x2, int y2)
{
    bool lineOk;
    if (!self || self->m_deviceKind == XPainterDevice_None || !self->m_drawLine)
        return false;
#if XPAINTER_PENSTYLE_ON
    /* NoPen：真正的无绘制——提前返回且不触发 GPU 同步（SYNC 模式的
       读回会用 FBO 旧内容覆盖帧中 CPU 直写，违背 untouched 语义）。 */
    if (self->m_state.m_penStyle == XPainterPenStyle_NoPen)
        return true;
    if (self->m_state.m_penStyle != XPainterPenStyle_SolidLine)
    {
        bool styledOk = painterDrawLineStyled(self, x1, y1, x2, y2);
        xgpu_sync_readback_if_requested(self);
        return styledOk;
    }
#endif /* XPAINTER_PENSTYLE_ON */
    lineOk = self->m_drawLine(self, x1, y1, x2, y2);
    xgpu_sync_readback_if_requested(self);
    return lineOk;
}

bool XPainter_drawLine_2(XPainter* self, const XPoint* p1, const XPoint* p2)
{
    if (!p1 || !p2) return false;
    return XPainter_drawLine(self, p1->x, p1->y, p2->x, p2->y);
}

bool XPainter_drawLine_3(XPainter* self, float x1, float y1,
                         float x2, float y2)
{
    if (!self || self->m_deviceKind == XPainterDevice_None || !self->m_drawLine)
        return false;
#if XPAINTER_PENSTYLE_ON
    /* NoPen：真正的无绘制——提前返回且不触发 GPU 同步，与 int 入口一致。 */
    if (self->m_state.m_penStyle == XPainterPenStyle_NoPen)
        return true;
    if (self->m_state.m_penStyle != XPainterPenStyle_SolidLine)
    {
        /* 虚线/点线：节距相位在整型用户坐标上计算（与 int 入口同一
           painterDrawLineStyled 管线），端点先按 painterRound 取整。 */
        bool styledOk = painterDrawLineStyled(self, painterRound(x1),
                                              painterRound(y1),
                                              painterRound(x2),
                                              painterRound(y2));
        xgpu_sync_readback_if_requested(self);
        return styledOk;
    }
#endif /* XPAINTER_PENSTYLE_ON */
    if (self->m_deviceKind == XPainterDevice_Image)
    {
        XImageTransform transform;
        float fx1, fy1, fx2, fy2;
        bool lineOk;
        if (!painterEffectiveTransform(&self->m_state, &transform))
            return false;
        if (!painterMapPoint(&transform, x1, y1, &fx1, &fy1) ||
            !painterMapPoint(&transform, x2, y2, &fx2, &fy2))
            return false;
#if XPAINTER_PATH_ON && XPAINTER_RENDERHINT_ON
        /* [2026-11-03 亚像素 AA] 对标 Qt raster：QLineF + Antialiasing
         * 走浮点覆盖率光栅化（QRasterPaintEngine 直接以浮点端点栅格化，
         * 亚像素定位是 AA 的核心价值）。取整后再 AA 等于白做。斜线判定
         * 与 int 入口同口径（轴向保持既有硬边快速路径零回归）。 */
        if ((self->m_state.m_renderHints & XPainterRenderHint_Antialiasing) != 0u &&
            (int)fx1 != (int)fx2 && (int)fy1 != (int)fy2)
        {
            lineOk = painterRaster_drawLineAntialiased(
                self, fx1, fy1, fx2, fy2, self->m_state.m_penWidth);
            xgpu_sync_readback_if_requested(self);
            return lineOk;
        }
#endif /* XPAINTER_PATH_ON && XPAINTER_RENDERHINT_ON */
        /* 无抗锯齿时的 aliased 输出：端点以浮点精度经过有效变换映射
           （缩放/旋转不损失用户空间小数），取整到设备像素后走与 int
           入口完全相同的设备坐标画线实现（裁剪/笔宽缩放/GPU 共用）。 */
        lineOk = painterRaster_drawLineDevice(self, painterRound(fx1),
                                              painterRound(fy1),
                                              painterRound(fx2),
                                              painterRound(fy2),
                                              &transform);
        xgpu_sync_readback_if_requested(self);
        return lineOk;
    }
    /* 录制/自定义后端：回调契约为整型用户坐标，按 painterRound 取整后
       复用 m_drawLine（录制内容回放时再经变换映射，语义一致）。 */
    {
        bool lineOk = self->m_drawLine(self, painterRound(x1),
                                       painterRound(y1),
                                       painterRound(x2),
                                       painterRound(y2));
        xgpu_sync_readback_if_requested(self);
        return lineOk;
    }
}

bool XPainter_drawPoint(XPainter* self, int x, int y)
{
    if (!self || self->m_deviceKind == XPainterDevice_None)
        return false;
    /* Qt QPicturePaintEngine::drawPoint() writes a dedicated PdcDrawPoint
       command.  Keep the command distinct from DrawLine so a recorded stream
       preserves the original operation and its point bounds. */
    if (self->m_deviceKind == XPainterDevice_Picture && self->m_picture &&
        !self->m_replaying)
        return XPicture_recordDrawPoint(self->m_picture, x, y);
    return XPainter_drawLine(self, x, y, x, y);
}

bool XPainter_drawPoint_2(XPainter* self, const XPoint* point)
{
    if (!point) return false;
    return XPainter_drawPoint(self, point->x, point->y);
}

/*
 * 按 Qt QRect 的几何边规范化填充输入。QPainter::fillRect(const QRect&)
 * 对负宽/高仍填充交换后的正区域，但任一轴为零时保持空操作；该辅助
 * 函数保留零轴信息并在 int64 中计算边界，避免 x + width 溢出。
 */
static bool painterNormalizeFillRect(const XRect* rect, XRect* out)
{
    int64_t left;
    int64_t top;
    int64_t right;
    int64_t bottom;
    int64_t width;
    int64_t height;
    if (!rect || !out) return false;
    left = rect->x;
    top = rect->y;
    right = left + (int64_t)rect->width;
    bottom = top + (int64_t)rect->height;
    if (right < left)
    {
        int64_t t = left;
        left = right;
        right = t;
    }
    if (bottom < top)
    {
        int64_t t = top;
        top = bottom;
        bottom = t;
    }
    width = right - left;
    height = bottom - top;
    out->x = left > INT_MAX ? INT_MAX :
             (left < INT_MIN ? INT_MIN : (int)left);
    out->y = top > INT_MAX ? INT_MAX :
             (top < INT_MIN ? INT_MIN : (int)top);
    out->width = width > INT_MAX ? INT_MAX : (width > 0 ? (int)width : 0);
    out->height = height > INT_MAX ? INT_MAX : (height > 0 ? (int)height : 0);
    return width > 0 && height > 0;
}

bool XPainter_drawRect(XPainter* self, const XRect* rect)
{
    bool ok;
    XRect normalized;
    int64_t left64;
    int64_t top64;
    int64_t x2_64;
    int64_t y2_64;
    int64_t right64;
    int64_t bottom64;
    int right;
    int bottom;
    if (!self) return false;
    if (!rect) return true;
    /* QRect/QPainter 允许单轴退化矩形绘制一条线；仅双零尺寸才是
       真正的空矩形。负尺寸先按 QRect::normalized() 规则处理。 */
    if (rect->width == 0 && rect->height == 0) return true;
    if (self->m_deviceKind == XPainterDevice_None)
        return false;
    /* QRect 的边界是 x 与 x + width（不是 width - 1）；单轴为零时
       仍须保留另一轴长度，故不能直接使用 XRect_normalized()，它会将
       退化矩形压缩为零尺寸。 */
    left64 = rect->x;
    top64 = rect->y;
    x2_64 = left64 + (int64_t)rect->width;
    y2_64 = top64 + (int64_t)rect->height;
    if (x2_64 < left64)
    {
        int64_t t = left64;
        left64 = x2_64;
        x2_64 = t;
    }
    if (y2_64 < top64)
    {
        int64_t t = top64;
        top64 = y2_64;
        y2_64 = t;
    }
    normalized.x = left64 > INT_MAX ? INT_MAX :
                   (left64 < INT_MIN ? INT_MIN : (int)left64);
    normalized.y = top64 > INT_MAX ? INT_MAX :
                   (top64 < INT_MIN ? INT_MIN : (int)top64);
    normalized.width = (x2_64 - left64) > INT_MAX ? INT_MAX :
                       (int)(x2_64 - left64);
    normalized.height = (y2_64 - top64) > INT_MAX ? INT_MAX :
                        (int)(y2_64 - top64);
    right64 = x2_64;
    bottom64 = y2_64;
    right = right64 > INT_MAX ? INT_MAX :
            (right64 < INT_MIN ? INT_MIN : (int)right64);
    bottom = bottom64 > INT_MAX ? INT_MAX :
             (bottom64 < INT_MIN ? INT_MIN : (int)bottom64);
    /* QPainter::drawRect 先用当前画刷填充，再用当前画笔描边。默认
       QBrush 是 NoBrush，因此普通边框调用仍只产生轮廓。 */
#if XPAINTER_BRUSH_ON
    if (self->m_state.m_brush.m_style != XPainterBrushStyle_NoBrush)
    {
        if (self->m_state.m_brush.m_style ==
            XPainterBrushStyle_SolidPattern)
        {
            if (!XPainter_fillRect(self, &normalized,
                                   self->m_state.m_brush.m_color))
                return false;
        }
        else
        {
#if XPAINTER_SHAPE_ON || XPAINTER_POLYGON_ON || XPAINTER_PATH_ON
            float xs[4];
            float ys[4];
            xs[0] = (float)normalized.x;                         ys[0] = (float)normalized.y;
            xs[1] = (float)normalized.x + (float)normalized.width;    ys[1] = ys[0];
            xs[2] = xs[1];                                  ys[2] = (float)normalized.y + (float)normalized.height;
            xs[3] = xs[0];                                  ys[3] = ys[2];
            if (!painterFillPolygonShape(self, 4, xs, ys,
                                         XPainterFillRule_OddEven))
                return false;
#else
            /* 形状、多边形和路径能力同时裁剪时，渐变只能退化为其当前颜色。 */
            if (!XPainter_fillRect(self, &normalized, self->m_state.m_brush.m_color))
                return false;
#endif /* XPAINTER_SHAPE_ON || XPAINTER_POLYGON_ON || XPAINTER_PATH_ON */
        }
    }
#else
    /* 画刷能力被裁剪时，drawRect 退化为仅使用当前画笔描边；不能再
       依赖历史 m_brushColor 强制填充，否则关闭特性后会产生隐藏状态。 */
#endif /* XPAINTER_BRUSH_ON */
    if (!self->m_drawLine)
        return true;
    /* 按四条边各画一条线：上、左、右、下。统一经过 drawLine()，
       这样 NoPen、虚线和画笔宽度等状态与单独画线保持一致。 */
    ok = XPainter_drawLine(self, normalized.x, normalized.y,
                           right, normalized.y);
    if (!ok) return false;
    ok = XPainter_drawLine(self, normalized.x, normalized.y,
                           normalized.x, bottom);
    if (!ok) return false;
    ok = XPainter_drawLine(self, right, normalized.y,
                           right, bottom);
    if (!ok) return false;
    ok = XPainter_drawLine(self, normalized.x, bottom,
                           right, bottom);
    return ok;
}

bool XPainter_drawRect_2(XPainter* self, float x, float y,
                         float width, float height)
{
    bool ok;
    float left, top, right, bottom, t;
    if (!self) return false;
    /* 对标 QPainter::drawRect(const QRectF&)：非有限坐标不产生可见
       输出；双零尺寸与 int 入口一致视为空矩形无操作。 */
    if (!isfinite(x) || !isfinite(y) ||
        !isfinite(width) || !isfinite(height))
        return true;
    if (width == 0.0f && height == 0.0f) return true;
    if (self->m_deviceKind == XPainterDevice_None)
        return false;
    /* QRectF::normalized：负宽/高交换几何边（按 x 与 x+width 的
       几何边界规则，与 int 版 drawRect 相同）。 */
    left = x;
    right = x + width;
    top = y;
    bottom = y + height;
    if (right < left) { t = left; left = right; right = t; }
    if (bottom < top) { t = top; top = bottom; bottom = t; }
#if XPAINTER_BRUSH_ON
    if (self->m_state.m_brush.m_style != XPainterBrushStyle_NoBrush)
    {
#if XPAINTER_SHAPE_ON || XPAINTER_POLYGON_ON || XPAINTER_PATH_ON
        /* 浮点外接矩形走多边形扫描填充（纯色与渐变同一管线），顶点
           保留浮点精度经有效变换映射——对标 Qt 光栅引擎把 QRectF
           当作设备空间多边形填充的口径。 */
        {
            float xs[4];
            float ys[4];
            xs[0] = left;  ys[0] = top;
            xs[1] = right; ys[1] = top;
            xs[2] = right; ys[2] = bottom;
            xs[3] = left;  ys[3] = bottom;
            if (!painterFillPolygonShape(self, 4, xs, ys,
                                         XPainterFillRule_OddEven))
                return false;
        }
#else
        {
            /* 形状/多边形/路径能力裁剪时退化为整型 fillRect。 */
            XRect normalized;
            normalized.x = painterRound(left);
            normalized.y = painterRound(top);
            normalized.width = painterRound(right) - normalized.x;
            normalized.height = painterRound(bottom) - normalized.y;
            if (!XPainter_fillRect(self, &normalized,
                                   self->m_state.m_brush.m_color))
                return false;
        }
#endif /* XPAINTER_SHAPE_ON || XPAINTER_POLYGON_ON || XPAINTER_PATH_ON */
    }
#endif /* XPAINTER_BRUSH_ON */
    if (!self->m_drawLine)
        return true;
    /* 四条边各画一条线（上、左、右、下，与 int 版边序一致），统一走
       浮点 drawLine 入口，使 NoPen/虚线/笔宽状态与单独画线一致。 */
    ok = XPainter_drawLine_3(self, left, top, right, top);
    if (!ok) return false;
    ok = XPainter_drawLine_3(self, left, top, left, bottom);
    if (!ok) return false;
    ok = XPainter_drawLine_3(self, right, top, right, bottom);
    if (!ok) return false;
    ok = XPainter_drawLine_3(self, left, bottom, right, bottom);
    return ok;
}

bool XPainter_drawRects(XPainter* self, const XRect* rects, int rectCount)
{
    int i;
    if (!self) return false;
    if (!rects || rectCount <= 0) return true;
    /* 与单个 drawRect 保持一致：批量接口也允许后端只提供画刷填充
       回调；Qt drawRects 在无画笔时仍应完成填充或成功空操作。 */
    if (self->m_deviceKind == XPainterDevice_None)
        return false;
    for (i = 0; i < rectCount; ++i)
        if (!XPainter_drawRect(self, &rects[i]))
            return false;
    return true;
}

bool XPainter_drawLines(XPainter* self, const XPoint* pointPairs, int pairCount)
{
    int i;
    if (!self) return false;
    if (!pointPairs || pairCount <= 0) return true;
    if (self->m_deviceKind == XPainterDevice_None || !self->m_drawLine)
        return false;
    for (i = 0; i < pairCount; ++i)
    {
        const XPoint* a = &pointPairs[i * 2];
        const XPoint* b = &pointPairs[i * 2 + 1];
        if (!XPainter_drawLine(self, a->x, a->y, b->x, b->y))
            return false;
    }
    return true;
}
bool XPainter_fillRect(XPainter* self, const XRect* rect, uint32_t color)
{
    bool fillOk;
    XRect normalized;
    (void)fillOk;
    if (!self) return false;
    if (!rect) return false;
    if (!painterNormalizeFillRect(rect, &normalized)) return true;
    if (self->m_deviceKind == XPainterDevice_None || !self->m_fillRect)
        return false;
    fillOk = self->m_fillRect(self, &normalized, color);
    xgpu_sync_readback_if_requested(self);
    return fillOk;
}

bool XPainter_fillRect_2(XPainter* self, const XRect* rect)
{
    XRect normalized;
    if (!self) return false;
    if (!rect) return false;
    if (!painterNormalizeFillRect(rect, &normalized)) return true;
    if (self->m_deviceKind == XPainterDevice_None)
        return false;
#if XPAINTER_BRUSH_ON
    if (self->m_state.m_brush.m_style == XPainterBrushStyle_NoBrush)
        return true;
    if (self->m_state.m_brush.m_style == XPainterBrushStyle_SolidPattern)
        return XPainter_fillRect(self, &normalized, self->m_state.m_brush.m_color);
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    /* 线性渐变 GPU 快速路径（方向 B 首步）：轴对齐渐变 LUT 纹理一次
       提交，替代整矩形软件光栅局部提交；不支持形态返回 false 走下方
       既有路径。 */
    if (self->m_state.m_brush.m_style ==
            XPainterBrushStyle_LinearGradientPattern &&
        painterGpuFillRectGradient(self, &normalized,
                                   &self->m_state.m_brush.m_gradient))
        return true;
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
#if XPAINTER_SHAPE_ON || XPAINTER_POLYGON_ON || XPAINTER_PATH_ON
    {
        float xs[4];
        float ys[4];
        xs[0] = (float)normalized.x;                         ys[0] = (float)normalized.y;
        xs[1] = (float)normalized.x + (float)normalized.width;    ys[1] = ys[0];
        xs[2] = xs[1];                                  ys[2] = (float)normalized.y + (float)normalized.height;
        xs[3] = xs[0];                                  ys[3] = ys[2];
        return painterFillPolygonShape(self, 4, xs, ys,
                                       XPainterFillRule_OddEven);
    }
#else
    return XPainter_fillRect(self, &normalized, self->m_state.m_brush.m_color);
#endif
#else
    return XPainter_fillRect(self, &normalized, self->m_state.m_brushColor);
#endif
}

bool XPainter_eraseRect(XPainter* self, const XRect* rect)
{
    if (!self) return false;
#if XPAINTER_BACKGROUND_ON && XPAINTER_BRUSH_ON
    /* Qt::eraseRect 直接把 state->bgBrush 传给 fillRect；临时切换当前
       画刷可以复用现有的纯色、渐变、NoBrush 和合成逻辑，同时不改动
       对外可观察的当前画刷状态。 */
    if (self->m_deviceKind == XPainterDevice_None)
        return XPainter_fillRect(self, rect, self->m_state.m_backgroundColor);
    {
        XPainterBrush savedBrush = self->m_state.m_brush;
        bool ok;
        self->m_state.m_brush = self->m_state.m_backgroundBrush;
        ok = XPainter_fillRect_2(self, rect);
        self->m_state.m_brush = savedBrush;
        return ok;
    }
#else
    return XPainter_fillRect(self, rect, self->m_state.m_backgroundColor);
#endif /* XPAINTER_BACKGROUND_ON && XPAINTER_BRUSH_ON */
}
bool XPainter_drawImage(XPainter* self, const XImage* image, int x, int y)
{
#if XPAINTER_IMAGE_RECT_ON
    int width;
    int height;
#endif /* XPAINTER_IMAGE_RECT_ON */
    if (!self) return false;
    if (!image) return false;
    if (XImage_isNull(image) || XImage_width(image) <= 0 ||
        XImage_height(image) <= 0)
        return true;
    if (self->m_deviceKind == XPainterDevice_None || !self->m_drawImage)
        return false;

#if XPAINTER_IMAGE_RECT_ON
    /* QPainter::drawImage(QPointF, QImage) 将图像物理尺寸除以 DPR
       作为逻辑目标尺寸（Qt 6.8 qpaintengine_raster.cpp 也沿用此
       约定）。记录器必须保留原始图像元数据，因此只在已经绑定
       XImage 的光栅路径中改用矩形重载。 */
    if (self->m_deviceKind == XPainterDevice_Image)
    {
        float scale = XImage_devicePixelRatio(image);
        if (scale > 0.0f && isfinite(scale) && scale != 1.0f)
        {
            XRect target;
            XRect source;
            width = XImage_width(image);
            height = XImage_height(image);
            target.x = x;
            target.y = y;
            target.width = painterRound((float)width / scale);
            target.height = painterRound((float)height / scale);
            source.x = 0;
            source.y = 0;
            source.width = width;
            source.height = height;
            if (target.width <= 0 || target.height <= 0)
                return true;
            return XPainter_drawImageRect(self, &target, image, &source);
        }
    }
#endif /* XPAINTER_IMAGE_RECT_ON */
    return self->m_drawImage(self, image, x, y);
}

bool XPainter_drawImage_2(XPainter* self, const XImage* image, const XPoint* pos)
{
    if (!pos) return false;
    return XPainter_drawImage(self, image, pos->x, pos->y);
}

#if XPAINTER_IMAGE_RECT_ON
bool XPainter_drawImage_3(XPainter* self, int x, int y, int width, int height,
                          const XImage* image, int sx, int sy, int sw, int sh)
{
    XRect target;
    XRect source;
    if (!self || !image) return false;
    /* 对标 QPainter::drawImage(int,int,int,int,const QImage&,int,int,
       int,int)：目标 (x,y,w,h)，源矩形 (sx,sy,sw,sh)。负目标宽高按
       Qt 规则改用源区域尺寸，非正源宽高表示取到图像边缘，越界裁剪
       与空区域语义全部由 drawImageRect 的 Qt 规则预处理承担。 */
    target.x = x;
    target.y = y;
    target.width = width;
    target.height = height;
    source.x = sx;
    source.y = sy;
    source.width = sw;
    source.height = sh;
    return XPainter_drawImageRect(self, &target, image, &source);
}
#endif /* XPAINTER_IMAGE_RECT_ON */

#if XPAINTER_IMAGE_RECT_ON
bool XPainter_drawImageRect(XPainter* self, const XRect* targetRect,
                            const XImage* image,
                            const XRect* sourceRect)
{
    XPainterImageRectParams params;
    int sourceX;
    int sourceY;
    int sourceWidth;
    int sourceHeight;
    int targetX;
    int targetY;
    int targetWidth;
    int targetHeight;
    if (!self || !targetRect || !image || !sourceRect)
        return false;
    if (XImage_isNull(image)) return true;
    if (!painterPrepareImageRect(targetRect, image, sourceRect, &params))
        return true;
    if (self->m_deviceKind == XPainterDevice_Image)
        return painterRaster_drawImageRect(self, &params, image);
    if (self->m_deviceKind == XPainterDevice_Picture)
    {
        XImage cropped;
        XImage scaled;
        const XImage* drawImage = &cropped;
        bool ok;
        sourceX = painterRound(params.m_sourceX);
        sourceY = painterRound(params.m_sourceY);
        sourceWidth = painterRound(params.m_sourceWidth);
        sourceHeight = painterRound(params.m_sourceHeight);
        targetX = painterRound(params.m_targetX);
        targetY = painterRound(params.m_targetY);
        targetWidth = painterRound(params.m_targetWidth);
        targetHeight = painterRound(params.m_targetHeight);
        if (sourceWidth <= 0 || sourceHeight <= 0 ||
            targetWidth <= 0 || targetHeight <= 0)
            return true;
        XImage_init(&cropped);
        {
            XRect source;
            source.x = sourceX;
            source.y = sourceY;
            source.width = sourceWidth;
            source.height = sourceHeight;
            XImage_copyRect(image, &source, &cropped);
        }
        if (XImage_isNull(&cropped))
        {
            XClassDeinit(&cropped);
            return false;
        }
        XImage_init(&scaled);
        if (XImage_width(&cropped) != targetWidth ||
            XImage_height(&cropped) != targetHeight)
        {
            XImage_scaled(&cropped, targetWidth, targetHeight,
                          0u, 0u, &scaled);
            if (XImage_isNull(&scaled))
            {
                XClassDeinit(&scaled);
                XClassDeinit(&cropped);
                return false;
            }
            drawImage = &scaled;
        }
        ok = XPainter_drawImage(self, drawImage, targetX, targetY);
        XClassDeinit(&scaled);
        XClassDeinit(&cropped);
        return ok;
    }
    return false;
}
#endif /* XPAINTER_IMAGE_RECT_ON */

#if XPAINTER_PIXMAP_ON
bool XPainter_drawPixmap(XPainter* self, const XPixmap* pixmap, int x, int y)
{
    XImage image;
    bool ok;
    int width;
    int height;
#if XPAINTER_IMAGE_RECT_ON
    float scale;
#endif /* XPAINTER_IMAGE_RECT_ON */
    if (!self || !pixmap) return false;
    if (XPixmap_isNull(pixmap)) return true;

    width = XPixmap_width(pixmap);
    height = XPixmap_height(pixmap);
    if (width <= 0 || height <= 0) return true;

    XImage_init(&image);
    XPixmap_toImage(pixmap, &image);
    if (XImage_isNull(&image))
    {
        XClassDeinit(&image);
        return true;
    }

#if XPAINTER_IMAGE_RECT_ON
    if (self->m_deviceKind == XPainterDevice_Picture &&
        self->m_picture && !self->m_replaying)
    {
        XRect target;
        XRect source;
        target.x = x;
        target.y = y;
        target.width = width;
        target.height = height;
        scale = XPixmap_devicePixelRatio(pixmap);
        if (!(scale > 0.0f) || !isfinite(scale)) scale = 1.0f;
        if (scale != 1.0f)
        {
            target.width = painterRound((float)width / scale);
            target.height = painterRound((float)height / scale);
        }
        source.x = 0;
        source.y = 0;
        source.width = width;
        source.height = height;
        ok = XPicture_recordDrawPixmap(self->m_picture, &image,
                                       &target, &source);
        XClassDeinit(&image);
        return ok;
    }
#endif /* XPAINTER_IMAGE_RECT_ON */

#if XPAINTER_IMAGE_RECT_ON
    scale = XPixmap_devicePixelRatio(pixmap);
    /* QPainter::drawPixmap(QPointF, QPixmap) sends a physical pixmap to a
       logical rectangle whose dimensions are divided by devicePixelRatio. */
    if (scale > 0.0f && isfinite(scale) && scale != 1.0f)
    {
        XRect target;
        XRect source;
        target.x = x;
        target.y = y;
        target.width = painterRound((float)width / scale);
        target.height = painterRound((float)height / scale);
        source.x = 0;
        source.y = 0;
        source.width = width;
        source.height = height;
        if (target.width <= 0 || target.height <= 0)
        {
            XClassDeinit(&image);
            return true;
        }
        ok = XPainter_drawImageRect(self, &target, &image, &source);
    }
    else
#endif /* XPAINTER_IMAGE_RECT_ON */
    {
        ok = XPainter_drawImage(self, &image, x, y);
    }
    XClassDeinit(&image);
    return ok;
}

bool XPainter_drawPixmap_2(XPainter* self, const XPixmap* pixmap,
                           const XPoint* pos)
{
    if (!pos) return false;
    return XPainter_drawPixmap(self, pixmap, pos->x, pos->y);
}

#if XPAINTER_IMAGE_RECT_ON
bool XPainter_drawPixmap_4(XPainter* self, const XRect* targetRect,
                             const XPixmap* pixmap,
                             const XRect* sourceRect)
{
    XImage image;
    bool ok;
    if (!self || !targetRect || !pixmap || !sourceRect)
        return false;
    if (XPixmap_isNull(pixmap)) return true;
    XImage_init(&image);
    XPixmap_toImage(pixmap, &image);
    if (XImage_isNull(&image))
    {
        XClassDeinit(&image);
        return true;
    }
#if XPAINTER_IMAGE_RECT_ON
    if (self->m_deviceKind == XPainterDevice_Picture &&
        self->m_picture && !self->m_replaying)
    {
        ok = XPicture_recordDrawPixmap(self->m_picture, &image,
                                       targetRect, sourceRect);
        XClassDeinit(&image);
        return ok;
    }
#endif /* XPAINTER_IMAGE_RECT_ON */
    ok = XPainter_drawImageRect(self, targetRect, &image, sourceRect);
    XClassDeinit(&image);
    return ok;
}

bool XPainter_drawPixmap_3(XPainter* self, int x, int y, int width, int height,
                           const XPixmap* pixmap, int sx, int sy, int sw,
                           int sh)
{
    XRect target;
    XRect source;
    if (!self || !pixmap) return false;
    /* 对标 QPainter::drawPixmap(int,int,int,int,const QPixmap&,int,int,
       int,int)：与 drawPixmapRect 同构，源矩形为像素图物理像素坐标，
       目标矩形为绘制器逻辑坐标；负目标尺寸/非正源尺寸/越界裁剪沿用
       drawImageRect 的 Qt 规则。 */
    target.x = x;
    target.y = y;
    target.width = width;
    target.height = height;
    source.x = sx;
    source.y = sy;
    source.width = sw;
    source.height = sh;
    return XPainter_drawPixmap_4(self, &target, pixmap, &source);
}
#endif /* XPAINTER_IMAGE_RECT_ON */

#if XPAINTER_TILED_PIXMAP_ON
/** @brief 计算非负取模，确保负平铺偏移按 Qt 规则向后环绕。 */
static int painterPixmapPositiveModulo(int value, int modulus)
{
    int result;
    if (modulus <= 0) return 0;
    result = value % modulus;
    return result < 0 ? result + modulus : result;
}

bool XPainter_drawTiledPixmap(XPainter* self, const XRect* rect,
                              const XPixmap* pixmap,
                              const XPoint* offset)
{
    XImage image;
    float scale;
    int physicalWidth;
    int physicalHeight;
    int tileWidth;
    int tileHeight;
    int offsetX;
    int offsetY;
    int y;
    if (!self || !rect || !pixmap) return false;
    if (XPixmap_isNull(pixmap) || rect->width <= 0 || rect->height <= 0)
        return true;

    /* Qt QPicturePaintEngine::drawTiledPixmap() stores one command carrying
       the source pixmap, logical target rectangle and offset.  Keep that
       command intact for portable recordings; replaying into another
       painter deliberately falls through to the normal tile expansion. */
    if (self->m_deviceKind == XPainterDevice_Picture &&
        self->m_picture && !self->m_replaying)
    {
        XImage recordedImage;
        bool recorded;
        XImage_init(&recordedImage);
        XPixmap_toImage(pixmap, &recordedImage);
        if (XImage_isNull(&recordedImage))
        {
            XClassDeinit(&recordedImage);
            return true;
        }
        recorded = XPicture_recordDrawTiledPixmap(self->m_picture,
                                                   &recordedImage,
                                                   rect, offset);
        XClassDeinit(&recordedImage);
        return recorded;
    }

    physicalWidth = XPixmap_width(pixmap);
    physicalHeight = XPixmap_height(pixmap);
    if (physicalWidth <= 0 || physicalHeight <= 0) return true;
    scale = XPixmap_devicePixelRatio(pixmap);
    if (!(scale > 0.0f) || !isfinite(scale)) scale = 1.0f;
    tileWidth = painterRound((float)physicalWidth / scale);
    tileHeight = painterRound((float)physicalHeight / scale);
    if (tileWidth <= 0 || tileHeight <= 0) return true;
    offsetX = offset ? offset->x : 0;
    offsetY = offset ? offset->y : 0;
    offsetX = painterPixmapPositiveModulo(offsetX, tileWidth);
    offsetY = painterPixmapPositiveModulo(offsetY, tileHeight);

    XImage_init(&image);
    XPixmap_toImage(pixmap, &image);
    if (XImage_isNull(&image))
    {
        XClassDeinit(&image);
        return true;
    }
    for (y = 0; y < rect->height; )
    {
        int sourceYLogical = offsetY;
        int remainingY = rect->height - y;
        int targetHeight = tileHeight - sourceYLogical;
        int x;
        if (targetHeight > remainingY) targetHeight = remainingY;
        if (targetHeight <= 0) break;
        for (x = 0; x < rect->width; )
        {
            int sourceXLogical = offsetX;
            int remainingX = rect->width - x;
            int targetWidth = tileWidth - sourceXLogical;
            XRect target;
            XRect source;
            if (targetWidth > remainingX) targetWidth = remainingX;
            if (targetWidth <= 0) break;
            target.x = rect->x + x;
            target.y = rect->y + y;
            target.width = targetWidth;
            target.height = targetHeight;
            source.x = painterRound((float)sourceXLogical * scale);
            source.y = painterRound((float)sourceYLogical * scale);
            source.width = painterRound((float)targetWidth * scale);
            source.height = painterRound((float)targetHeight * scale);
            if (source.width > 0 && source.height > 0 &&
                !XPainter_drawImageRect(self, &target, &image, &source))
            {
                XClassDeinit(&image);
                return false;
            }
            x += targetWidth;
            offsetX = 0;
        }
        y += targetHeight;
        offsetY = 0;
        offsetX = offset ? painterPixmapPositiveModulo(offset->x, tileWidth) : 0;
    }
    XClassDeinit(&image);
    return true;
}
#endif /* XPAINTER_TILED_PIXMAP_ON */
#endif /* XPAINTER_PIXMAP_ON */

bool XPainter_drawPicture(XPainter* self, const XPicture* picture, int x, int y)
{
    bool ok;
    if (!self || !picture) return false;
    if (self->m_deviceKind == XPainterDevice_None) return false;
    if (!XPainter_save(self)) return false;
    XPainter_translate(self, (float)x, (float)y);
    ok = XPicture_play(picture, self);
    XPainter_restore(self);
    return ok;
}

void XPainter_setFont(XPainter* self, const XFont* font)
{
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    if (font)
        XClassCopy(&self->m_state.m_font, font);
    else {
        /* NULL 表示恢复默认字体；只有这个分支需要先释放旧字符串，
           XClassCopy() 自身已经负责替换目标资源。 */
        XClassDeinit((XClass*)&self->m_state.m_font);
        XFont_init(&self->m_state.m_font);
    }
    /* Qt QPicturePaintEngine::updateFont() serializes the complete font
       whenever the font state changes (qpaintengine_pic.cpp:208-216).
       The portable snapshot deliberately records after the local state is
       updated, and replay restores state directly without recursing. */
    if (self->m_deviceKind == XPainterDevice_Picture && self->m_picture &&
        !self->m_replaying)
        (void)XPicture_recordSetFont(self->m_picture, font);
}

const XFont* XPainter_font(const XPainter* self)
{
    return self ? &self->m_state.m_font : NULL;
}

/* ========== 内置点阵文本（数据来自 XFont provider，算法在本文件实现） ========== */

/* ---------- 内部工具：UTF-8 解码 / 缩放 / 逐字形绘制 ---------- */

/**
 * @brief      解码下一个 UTF-8 码点并前进指针。
 * @param p 输入指针（指向 const char*，调用后前进到该字符之后）。
 * @return 解码得到的 Unicode 码点；无效序列返回 0xFFFD 并只前进 1 字节。
 * @note       只支持合法 1~4 字节 UTF-8；C 字符串以 NUL 结尾，越界/
 *             悬垂续字节会撞上 NUL 而被判定为无效，不会越界读取。
 */
static uint32_t painter8x16DecodeNext(const char** p)
{
    const unsigned char* s = (const unsigned char*)*p;
    unsigned char c0 = s[0];
    uint32_t cp;
    int extra;
    int i;
    if (c0 < 0x80u)
    {
        *p += 1;
        return c0;
    }
    if (c0 < 0xC2u || c0 >= 0xF5u)
        goto invalid; /* 悬垂续字节、残缺 2 字节首字节或超范围 4 字节头 */
    if (c0 < 0xE0u)
    {
        extra = 1; cp = c0 & 0x1Fu;
    }
    else if (c0 < 0xF0u)
    {
        extra = 2; cp = c0 & 0x0Fu;
    }
    else
    {
        extra = 3; cp = c0 & 0x07u;
    }
    for (i = 0; i < extra; ++i)
    {
        unsigned char cc = s[1 + i];
        if ((cc & 0xC0u) != 0x80u)
            goto invalid;
        cp = (cp << 6) | (cc & 0x3Fu);
    }
    if ((extra == 1 && cp < 0x80u) ||
        (extra == 2 && cp < 0x800u) ||
        (cp >= 0xD800u && cp <= 0xDFFFu) ||
        cp > 0x10FFFFu)
        goto invalid;
    *p += 1 + extra;
    return cp;
invalid:
    *p += 1;
    return 0xFFFDu;
}

/**
 * @brief      按字节区间边界解码下一个 UTF-8 码点（有界版本）。
 * @param p   输入指针（指向 const char*，调用后前进到该字符之后）。
 * @param end 字节区间结束位置（排他）。
 * @return 解码得到的 Unicode 码点；到达 end 时返回 0（哨兵，正常文本
 *         不含 NUL，0 不会被当作有效码点）；无效序列返回 0xFFFD 并只
 *         前进 1 字节。
 * @note       区间边界必须落在完整码点边界上；实现绝不越界读取。
 */
static uint32_t painter8x16DecodeNextBounded(const char** p, const char* end)
{
    const unsigned char* s;
    const unsigned char* e;
    unsigned char c0;
    uint32_t cp;
    int extra;
    int i;
    if (!p || !*p || *p >= end)
        return 0;
    s = (const unsigned char*)*p;
    e = (const unsigned char*)end;
    c0 = s[0];
    if (c0 < 0x80u)
    {
        *p += 1;
        return c0;
    }
    if (c0 < 0xC2u || c0 >= 0xF5u)
        goto invalid;
    if (c0 < 0xE0u)
    {
        extra = 1; cp = c0 & 0x1Fu;
    }
    else if (c0 < 0xF0u)
    {
        extra = 2; cp = c0 & 0x0Fu;
    }
    else
    {
        extra = 3; cp = c0 & 0x07u;
    }
    for (i = 0; i < extra; ++i)
    {
        if (s + 1 + i >= e)
            goto invalid;
        else
        {
            unsigned char cc = s[1 + i];
            if ((cc & 0xC0u) != 0x80u)
                goto invalid;
            cp = (cp << 6) | (cc & 0x3Fu);
        }
    }
    if ((extra == 1 && cp < 0x80u) ||
        (extra == 2 && cp < 0x800u) ||
        (cp >= 0xD800u && cp <= 0xDFFFu) ||
        cp > 0x10FFFFu)
        goto invalid;
    *p += 1 + extra;
    return cp;
invalid:
    *p += 1;
    return 0xFFFDu;
}

/** @brief 将位图坐标映射到当前 XFont_setPixelSize() 的设备像素。 */
static int painter8x16Edge(int base, float scale)
{
    float value;
    if (base < 0 || !(scale > 0.0f) || !isfinite(scale))
        return 0;
    value = (float)base * scale;
    return value > 0.0f ? (int)(value + 0.5f) : 0;
}

static int painter8x16Metric(int base, float scale)
{
    int value = painter8x16Edge(base, scale);
    return value > 0 ? value : (base > 0 ? 1 : 0);
}

/**
 * @brief      计算 LVGL 字形描述中的设备坐标顶部。
 * @details    与 LVGL lv_draw_label.c 保持相同的公式：
 *             line_top + (line_height - base_line) - box_h - ofs_y。
 *             这里 baselineY 已经是 line_top + (line_height - base_line)，
 *             因此字形顶部为 baselineY - box_h - ofs_y。
 */
static float painter8x16GlyphOriginY(int baselineY, float transformY,
                                     float scale,
                                     const PainterBitmapFontTable* table,
                                     const XFontGlyphDsc* dsc)
{
    float boxHeight = dsc ? (float)dsc->box_h
                          : (table ? (float)table->m_height : 0.0f);
    float ofsY = dsc ? (float)dsc->ofs_y : 0.0f;
    return (float)baselineY + transformY - (boxHeight + ofsY) * scale;
}

/**
 * @brief      读取原始点阵单元。
 * @details    每个单元的用户空间范围严格为 [x,x+1) x [y,y+1)，与
 *             最近邻缩放路径填充的矩形完全一致；范围外按背景处理。
 */
static int painter8x16MaskValue(const unsigned char* glyph,
                                const PainterBitmapFontTable* table,
                                int x, int y)
{
    if (!glyph || !table || x < 0 || x >= table->m_width ||
        y < 0 || y >= table->m_height)
        return 0;
    if (table->m_bpp == 1)
        return (glyph[y * table->m_rowBytes + x / 8] &
                (0x80u >> (x % 8))) != 0u ? 1 : 0;
    if (table->m_bpp > 1)
    {
        int bit;
        int value = 0;
        int i;
        /* LVGL fmt_txt stores every pixel MSB first, including 4bpp data. */
        for (i = 0; i < table->m_bpp; ++i)
        {
            bit = x * table->m_bpp + i;
            value = (value << 1) |
                    ((glyph[y * table->m_rowBytes + bit / 8] >>
                      (7 - (bit % 8))) & 1u);
        }
        return value;
    }
    return 0;
}

static int painter8x16MaskBit(const unsigned char* glyph,
                              const PainterBitmapFontTable* table,
                              int x, int y)
{
    return painter8x16MaskValue(glyph, table, x, y) != 0 ? 1 : 0;
}

static int painter8x16FloorInt(float value);
static int painter8x16CeilInt(float value);

/** @brief 读取 LVGL 灰度单元的归一化覆盖率。 */
static float painter8x16MaskCoverage(const unsigned char* glyph,
                                     const PainterBitmapFontTable* table,
                                     int x, int y)
{
    int value;
    if (!glyph || !table || table->m_bpp <= 0)
        return 0.0f;
    value = painter8x16MaskValue(glyph, table, x, y);
    if (value <= 0)
        return 0.0f;
    if (table->m_bpp == 1)
        return 1.0f;
    return (float)value / (float)((1u << table->m_bpp) - 1u);
}

#define XPAINTER_TEXT_AA_CORNER_RADIUS 0.35f
#define XPAINTER_TEXT_AA_DIAGONAL_RADIUS 0.28f

/** @brief 判断黑色单元的某个外凸转角是否暴露在轮廓上。 */
static bool painter8x16CornerExposed(const unsigned char* glyph,
                                     const PainterBitmapFontTable* table,
                                     int cellX, int cellY, int cornerX,
                                     int cornerY)
{
    return painter8x16MaskBit(glyph, table, cellX + cornerX, cellY) == 0 &&
           painter8x16MaskBit(glyph, table, cellX, cellY + cornerY) == 0 &&
           painter8x16MaskBit(glyph, table, cellX + cornerX,
                              cellY + cornerY) == 0;
}

/**
 * @brief 判断黑色单元是否只通过一个角与另一个黑色单元相接。
 * @details 两个正交邻居为空而对角邻居为黑时，点阵轮廓在这里会形成
 *          最明显的阶梯尖角；该规则只处理这个局部角，不触碰三黑一白
 *          的连续笔画转角。
 */
static bool painter8x16DiagonalCorner(const unsigned char* glyph,
                                      const PainterBitmapFontTable* table,
                                      int cellX, int cellY, int cornerX,
                                      int cornerY)
{
    int sideA = painter8x16MaskBit(glyph, table, cellX + cornerX, cellY);
    int sideB = painter8x16MaskBit(glyph, table, cellX, cellY + cornerY);
    int diagonal = painter8x16MaskBit(glyph, table, cellX + cornerX,
                                      cellY + cornerY);
    return sideA == 0 && sideB == 0 && diagonal != 0;
}

/** @brief 判断黑色单元是否处于黑白边界上。 */
static bool painter8x16BoundaryCell(const unsigned char* glyph,
                                    const PainterBitmapFontTable* table,
                                    int cellX, int cellY)
{
    return painter8x16MaskBit(glyph, table, cellX, cellY) &&
           (painter8x16MaskBit(glyph, table, cellX - 1, cellY) == 0 ||
            painter8x16MaskBit(glyph, table, cellX + 1, cellY) == 0 ||
            painter8x16MaskBit(glyph, table, cellX, cellY - 1) == 0 ||
            painter8x16MaskBit(glyph, table, cellX, cellY + 1) == 0);
}

/**
 * @brief      对单个黑色点阵单元的外凸角做局部圆弧重建。
 * @details    半径小于源单元的一半，只重建暴露的外凸角；直边和黑色
 *             单元内部完全不变。这样 2x 放大时至少有约一个设备像素
 *             的灰度过渡，能消除点阵台阶，同时不会侵蚀细笔画主体。
 *             圆弧是四分之一圆的等价低成本表示，适合无第三方库的嵌入式
 *             光栅路径；目标像素覆盖率仍由外层采样得到。
 */
static float painter8x16SmoothMaskSample(const unsigned char* glyph,
                                         const PainterBitmapFontTable* table,
                                         float sourceX, float sourceY)
{
    const float radius = XPAINTER_TEXT_AA_CORNER_RADIUS;
    int cellX;
    int cellY;
    float localX;
    float localY;
    if (!glyph || !isfinite(sourceX) || !isfinite(sourceY))
        return 0.0f;
    cellX = painter8x16FloorInt(sourceX);
    cellY = painter8x16FloorInt(sourceY);
    localX = sourceX - (float)cellX;
    localY = sourceY - (float)cellY;
    if (!painter8x16MaskBit(glyph, table, cellX, cellY))
        return 0.0f;

    /* 凸角使用几何圆弧。直边严格保留点阵单元的 0/1 覆盖，避免在长
       直边上叠加一圈灰边；目标像素跨过直边时，外层面积采样自然会
       产生真实覆盖率。 */
    if (localX < radius && localY < radius &&
        painter8x16CornerExposed(glyph, table, cellX, cellY, -1, -1))
    {
        float dx = radius - localX;
        float dy = radius - localY;
        return dx * dx + dy * dy <= radius * radius ? 1.0f : 0.0f;
    }
    if (localX >= 1.0f - radius && localY < radius &&
        painter8x16CornerExposed(glyph, table, cellX, cellY, 1, -1))
    {
        float dx = localX - (1.0f - radius);
        float dy = radius - localY;
        return dx * dx + dy * dy <= radius * radius ? 1.0f : 0.0f;
    }
    if (localX < radius && localY >= 1.0f - radius &&
        painter8x16CornerExposed(glyph, table, cellX, cellY, -1, 1))
    {
        float dx = radius - localX;
        float dy = localY - (1.0f - radius);
        return dx * dx + dy * dy <= radius * radius ? 1.0f : 0.0f;
    }
    if (localX >= 1.0f - radius && localY >= 1.0f - radius &&
        painter8x16CornerExposed(glyph, table, cellX, cellY, 1, 1))
    {
        float dx = localX - (1.0f - radius);
        float dy = localY - (1.0f - radius);
        return dx * dx + dy * dy <= radius * radius ? 1.0f : 0.0f;
    }

    /* 对角相接的两个黑色单元只共享一个顶点。用更小的局部曲线削掉
       这个顶点周围的尖角，既不把它们桥接起来，也不削弱连续笔画。 */
    {
        const float diagonalRadius = XPAINTER_TEXT_AA_DIAGONAL_RADIUS;
        float dx;
        float dy;
        if (localX < diagonalRadius && localY < diagonalRadius &&
            painter8x16DiagonalCorner(glyph, table, cellX, cellY, -1, -1))
        {
            dx = diagonalRadius - localX;
            dy = diagonalRadius - localY;
            return dx * dx + dy * dy > diagonalRadius * diagonalRadius
                       ? 1.0f : 0.0f;
        }
        if (localX >= 1.0f - diagonalRadius && localY < diagonalRadius &&
            painter8x16DiagonalCorner(glyph, table, cellX, cellY, 1, -1))
        {
            dx = localX - (1.0f - diagonalRadius);
            dy = diagonalRadius - localY;
            return dx * dx + dy * dy > diagonalRadius * diagonalRadius
                       ? 1.0f : 0.0f;
        }
        if (localX < diagonalRadius && localY >= 1.0f - diagonalRadius &&
            painter8x16DiagonalCorner(glyph, table, cellX, cellY, -1, 1))
        {
            dx = diagonalRadius - localX;
            dy = localY - (1.0f - diagonalRadius);
            return dx * dx + dy * dy > diagonalRadius * diagonalRadius
                       ? 1.0f : 0.0f;
        }
        if (localX >= 1.0f - diagonalRadius &&
            localY >= 1.0f - diagonalRadius &&
            painter8x16DiagonalCorner(glyph, table, cellX, cellY, 1, 1))
        {
            dx = localX - (1.0f - diagonalRadius);
            dy = localY - (1.0f - diagonalRadius);
            return dx * dx + dy * dy > diagonalRadius * diagonalRadius
                       ? 1.0f : 0.0f;
        }
    }

    return 1.0f;
}

/**
 * @brief      计算放大后目标像素的真实点阵单元覆盖率。
 * @details    pixelX/pixelY 是目标像素左上角相对字形原点的设备坐标。
 *             目标像素反投影到点阵坐标后，使用固定 16x16 子采样估计黑色
 *             源单元的面积。每个源单元都是 [x,x+1) x [y,y+1)，所以黑色
 *             单元内部严格保持 1.0；外凸角和对角接缝使用局部曲线
 *             产生中间值，白色区域不会被扩张。
 *             该实现不依赖距离场或 smoothstep，避免量化误差造成的细笔画
 *             断裂。
 */
static float painter8x16GlyphCoverage(const unsigned char* glyph,
                                       const PainterBitmapFontTable* table,
                                       float pixelX, float pixelY,
                                       float scale)
{
    enum { XPAINTER_TEXT_AA_GRID = 16 };
    float left;
    float top;
    float right;
    float bottom;
    float area = 0.0f;
    int firstX;
    int lastX;
    int firstY;
    int lastY;
    int cellY;
    if (!glyph || !table || !(scale > 0.0f) || !isfinite(scale))
        return 0.0f;
    left = pixelX / (float)scale;
    top = pixelY / (float)scale;
    right = (pixelX + 1.0f) / (float)scale;
    bottom = (pixelY + 1.0f) / (float)scale;
    if (right <= 0.0f || left >= (float)table->m_width ||
        bottom <= 0.0f || top >= (float)table->m_height)
        return 0.0f;
    /* 首先保留精确面积结果，直边和内部源单元不会因滤波变淡。 */
    firstX = painter8x16FloorInt(left);
    lastX = painter8x16CeilInt(right) - 1;
    firstY = painter8x16FloorInt(top);
    lastY = painter8x16CeilInt(bottom) - 1;
    for (cellY = firstY; cellY <= lastY; ++cellY)
    {
        float cellTop = (float)cellY;
        float cellBottom = cellTop + 1.0f;
        float overlapY = fminf(bottom, cellBottom) -
                         fmaxf(top, cellTop);
        int cellX;
        if (overlapY <= 0.0f)
            continue;
        for (cellX = firstX; cellX <= lastX; ++cellX)
        {
            float cellLeft;
            float cellRight;
            float overlapX;
            {
                int mask = painter8x16MaskValue(glyph, table, cellX, cellY);
                float maskCoverage;
                if (mask == 0)
                    continue;
                maskCoverage = painter8x16MaskCoverage(glyph, table,
                                                       cellX, cellY);
                cellLeft = (float)cellX;
                cellRight = cellLeft + 1.0f;
                overlapX = fminf(right, cellRight) -
                           fmaxf(left, cellLeft);
                if (overlapX > 0.0f)
                    area += overlapX * overlapY * maskCoverage;
            }
        }
    }
    area *= scale * scale;
    /* LVGL 多 bpp 位图已经携带字形边缘覆盖率。直接对这些覆盖率做
       面积采样，原生字号（scale=1）就会得到与 LVGL 相同的 0/85/170/255
       边缘；缩放时也只会在目标像素真实跨过源单元边界的位置产生过渡。
       不能再走二值的圆角/双线性重建，否则会丢掉 LVGL 的灰度层次，细节
       会变成断裂或刺状边缘。 */
    if (table->m_bpp > 1)
    {
        if (area <= 0.0f) return 0.0f;
        if (area >= 1.0f) return 1.0f;
        return area;
    }
    /* 只有真实外凸角使用局部子像素覆盖；直边直接返回精确矩形面积。 */
    {
        int hasFeature = 0;
        int y;
        for (y = firstY; y <= lastY && !hasFeature; ++y)
        {
            int x;
            for (x = firstX; x <= lastX && !hasFeature; ++x)
            {
                if (painter8x16BoundaryCell(glyph, table, x, y) &&
                    fminf(right, (float)x + 1.0f) > fmaxf(left, (float)x) &&
                    fminf(bottom, (float)y + 1.0f) > fmaxf(top, (float)y))
                    hasFeature = 1;
            }
        }
        if (hasFeature)
        {
            float covered = 0.0f;
            int sy;
            for (sy = 0; sy < XPAINTER_TEXT_AA_GRID; ++sy)
            {
                int sx;
                float sampleY = (pixelY +
                                 ((float)sy + 0.5f) /
                                 (float)XPAINTER_TEXT_AA_GRID) /
                                (float)scale;
                for (sx = 0; sx < XPAINTER_TEXT_AA_GRID; ++sx)
                {
                    float sampleX = (pixelX +
                                     ((float)sx + 0.5f) /
                                     (float)XPAINTER_TEXT_AA_GRID) /
                                    (float)scale;
                    covered += painter8x16SmoothMaskSample(
                        glyph, table, sampleX, sampleY);
                }
            }
            return covered /
                   (float)(XPAINTER_TEXT_AA_GRID * XPAINTER_TEXT_AA_GRID);
        }
    }
    if (area <= 0.0f)
        return 0.0f;
    if (area >= 1.0f)
        return 1.0f;
    return area;
}

/** @brief 把有限浮点坐标向下取整并限制到 int 范围。 */
static int painter8x16FloorInt(float value)
{
    float result;
    if (!isfinite(value))
        return 0;
    result = floorf(value);
    if (result <= (float)INT_MIN)
        return INT_MIN;
    if (result >= (float)INT_MAX)
        return INT_MAX;
    return (int)result;
}

/** @brief 把有限浮点坐标向上取整并限制到 int 范围。 */
static int painter8x16CeilInt(float value)
{
    float result;
    if (!isfinite(value))
        return 0;
    result = ceilf(value);
    if (result <= (float)INT_MIN)
        return INT_MIN;
    if (result >= (float)INT_MAX)
        return INT_MAX;
    return (int)result;
}

/**
 * @brief      判断当前文字是否可以走无变换的软件抗锯齿路径。
 * @note       变换后的点阵字形仍交给原有矩形路径处理，避免直接写设备
 *             像素时绕过世界/视图变换；后续矢量字形后端可覆盖该限制。
 *             例外（DPR 纯缩放准入，见函数体注）：状态 DPR≠1 且有效
 *             变换为纯轴对齐等比缩放（可含平移）时放行——消费端
 *             （轮廓 SW-AA / 点阵 AA）按设备像素字号光栅，旋转/剪切
 *             与 dpr=1 的世界缩放仍回退矩形/fillPath 旧路径。
 */
static bool painter8x16CanAntialias(const XPainter* painter)
{
    XImageTransform transform;
    if (!painter || painter->m_deviceKind != XPainterDevice_Image ||
        !painter->m_image)
        return false;
#if XPAINTER_RENDERHINT_ON
    if ((painter->m_state.m_renderHints &
         XPainterRenderHint_TextAntialiasing) == 0u)
        return false;
#else
    return false;
#endif /* XPAINTER_RENDERHINT_ON */
    if (!painterEffectiveTransform(&painter->m_state, &transform))
        return false;
    /* DPR 纯缩放准入（Qt qpaintengine_raster.cpp:2757-2880：字形光栅按
       s->matrix 整体缩放到设备像素，等价「先放大再选字号」）：仅当状态
       DPR≠1 时放行纯轴对齐等比缩放（可含平移）。dpr=1 恒走下方旧判定
       ——世界/视图矩阵缩放的文本保持旧回退（点阵最近邻矩形路径 /
       轮廓 fillPath），旧行为逐位零回归。GPU 端在 XWidget 层已对 dpr>1
       关闭，本分支对 GPU 调用点（点阵图集/轮廓字形键的 antialias 判定）
       实际不可达。 */
    if (painter->m_state.m_devicePixelRatio != 1.0f &&
        painterMatrixUniformScale(&transform, NULL))
        return true;
    /* 仅支持单位缩放/旋转的平移。整数 translate 与旧矩形路径完全
       重合；分数平移也按目标像素真实面积处理，便于离屏绘制验证。 */
    return fabsf(transform.m11 - 1.0f) < 0.0001f &&
           fabsf(transform.m12) < 0.0001f &&
           fabsf(transform.m21) < 0.0001f &&
           fabsf(transform.m22 - 1.0f) < 0.0001f &&
           fabsf(transform.m13) < 0.0001f &&
           fabsf(transform.m23) < 0.0001f &&
           fabsf(transform.m33 - 1.0f) < 0.0001f &&
           isfinite(transform.dx) && isfinite(transform.dy);
}

/**
 * @brief      以覆盖率绘制放大后的点阵字形。
 * @details    颜色覆盖率通过 Alpha 参与现有合成器，因而保留当前透明度、
 *             裁剪和 CompositionMode 语义；记录后端继续使用原有矩形命令。
 */
static void painter8x16DrawGlyphAntialiased(XPainter* painter, int x,
                                             int baselineY, uint32_t color,
                                             const unsigned char* glyph,
                                             float scale,
                                             const PainterBitmapFontTable* table,
                                             const XFontGlyphDsc* dsc)
{
    uint32_t effective;
    XImageTransform transform;
    const uint8_t* contrastLut;
    float originX;
    float originY;
    float glyphWidth;
    float glyphHeight;
    int firstX;
    int lastX;
    int firstY;
    int lastY;
    int y;
    float italicShear; /* §8.0g11 斜体合成倾斜（0=正体）。 */
    if (!painter || !glyph || !table || !(scale > 0.0f) || !isfinite(scale))
        return;
    if (!painterEffectiveTransform(&painter->m_state, &transform))
        return;
    effective = painterApplyOpacity(color, painter->m_state.m_opacity);
    /* text-contrast-gamma：点阵 AA 缩放链原为 coverage*255 直出、无
     * γ，与轮廓字混合端（painterGlyphAlphaBlend 查同一 LUT）同屏浓淡
     * 分叉——此处对齐同曲线（LUT 0/255 两端恒等，覆盖 0 的跳过与
     * 255 直写实墨语义不变）。分档键=本 painter 状态 DPR。 */
    contrastLut = painterTextContrastLut(
        painter->m_state.m_devicePixelRatio);
    glyphWidth = (float)(dsc ? dsc->box_w : table->m_width) * scale;
    glyphHeight = (float)(dsc ? dsc->box_h : table->m_height) * scale;
    italicShear = XFont_italic(&painter->m_state.m_font)
                      ? XPAINTER_SYNTHETIC_ITALIC_SHEAR : 0.0f;
    if (painter->m_state.m_devicePixelRatio != 1.0f &&
        painterMatrixUniformScale(&transform, NULL) &&
        (fabsf(transform.m11 - 1.0f) > 0.0001f ||
         fabsf(transform.m22 - 1.0f) > 0.0001f))
    {
        /* DPR 纯缩放（点阵字形按设备块映射）：每个逻辑字形像素渲染为
           (scale*m11, scale*m22) 设备像素块——原点经有效变换映射
           （originX = x*m11+dx、originY = baselineY*m22+dy 平移到字形
           顶部），逐设备像素取其所属源单元的覆盖率直读（整数吸附块
           采样，同一单元块内恒取同一覆盖值，不做亚像素滤波——对齐
           非缩放口径下 bpp>1 单元覆盖率直读语义；dpr=2 时 1px 笔画
           落 2px 实芯块，最近邻语义与 Qt 点阵字形 hidpi 呈现一致）。
           仅状态 DPR≠1 且实际缩放（m11/m22≠1，含世界尺度抵消 dpr 后
           的恒等尺度的排除）进入本分支；dpr=1 或缩放恰为 1 落回下方
           逐位保留的旧逐像素覆盖积分循环。 */
        float devOriginX = ((float)x +
                            (float)(dsc ? dsc->ofs_x : 0) * scale) *
                           transform.m11 + transform.dx;
        /* 设备 Y 原点与 painter8x16GlyphOriginY 公式同源（baselineY +
           transformY - (box_h+ofs_y)*scale，整链经缩放映射）。 */
        float devOriginY = painter8x16GlyphOriginY(
            0, (float)baselineY * transform.m22 + transform.dy,
            scale * transform.m22, table, dsc);
        float blockW = scale * transform.m11;
        float blockH = scale * transform.m22;
        float invBlockW = 1.0f / blockW;
        float invBlockH = 1.0f / blockH;
        float baselineDevY = (float)baselineY * transform.m22 +
                             transform.dy;
        /* 斜体合成逐行右移：设备空间行差 = 逻辑行差 × m22，右移量按
           X 轴尺度放大（shear·m11/m22·(基线设备Y - 行设备Y)），与
           旧路径逻辑口径同源。 */
        float shearPerRow = (italicShear != 0.0f)
                                ? italicShear * (transform.m11 /
                                                 transform.m22)
                                : 0.0f;
        int glyphCols = dsc ? dsc->box_w : table->m_width;
        int glyphRows = dsc ? dsc->box_h : table->m_height;
        float shiftTop;
        float shiftBottom;
#if XFONT_TEXT_GRIDFIT
        /* 网格对齐（与轮廓字 SW-AA 路径同旋钮同口径）：设备原点就近
         * 吸附整设备像素，消除亚像素相位彩票。 */
        devOriginX = (float)painter8x16FloorInt(devOriginX + 0.5f);
        devOriginY = (float)painter8x16FloorInt(devOriginY + 0.5f);
#endif
        firstY = painter8x16FloorInt(devOriginY);
        lastY = painter8x16CeilInt(devOriginY +
                                   (float)glyphRows * blockH) - 1;
        /* 斜体行移随行高变化：顶行位移最大（正 shear 右移）、底行最
           小，扫描范围按两端位移外扩（无斜体时两值恒 0）。 */
        shiftTop = shearPerRow * (baselineDevY - (float)firstY);
        shiftBottom = shearPerRow *
                      (baselineDevY - (float)lastY - 1.0f);
        firstX = painter8x16FloorInt(
            devOriginX + ((shiftTop < shiftBottom) ? shiftTop
                                                    : shiftBottom));
        lastX = painter8x16CeilInt(
            devOriginX + (float)glyphCols * blockW +
            ((shiftTop > shiftBottom) ? shiftTop : shiftBottom)) - 1;
        /* 避免字形在设备外时逐像素走完整个巨大坐标范围。 */
        if (firstX < 0) firstX = 0;
        if (firstY < 0) firstY = 0;
        if (lastX >= XImage_width(painter->m_image))
            lastX = XImage_width(painter->m_image) - 1;
        if (lastY >= XImage_height(painter->m_image))
            lastY = XImage_height(painter->m_image) - 1;
        for (y = firstY; y <= lastY; ++y)
        {
            int srcRow = (int)floorf(((float)y - devOriginY) * invBlockH);
            float shearShift = shearPerRow * (baselineDevY - (float)y);
            int pixelX;
            if (srcRow < 0 || srcRow >= glyphRows)
                continue;
            for (pixelX = firstX; pixelX <= lastX; ++pixelX)
            {
                int srcCol = (int)floorf(((float)pixelX - devOriginX -
                                          shearShift) * invBlockW);
                float coverage;
                unsigned alpha;
                if (srcCol < 0 || srcCol >= glyphCols)
                    continue;
                coverage = painter8x16MaskCoverage(glyph, table,
                                                   srcCol, srcRow);
                if (coverage <= 0.0f)
                    continue;
                alpha = contrastLut[(unsigned)(coverage * 255.0f + 0.5f)];
                if (alpha != 0u)
                    painterRaster_putPixel(painter, pixelX, y,
                                            painterApplyOpacityByte(effective,
                                                                     (uint8_t)alpha));
            }
        }
        return;
    }
    originX = (float)x + transform.dx +
              (float)(dsc ? dsc->ofs_x : 0) * scale;
    originY = painter8x16GlyphOriginY(baselineY, transform.dy, scale, table,
                                      dsc);
#if XFONT_TEXT_GRIDFIT
    /* 网格对齐（与轮廓字 SW-AA 路径同旋钮同口径）：origin 就近吸附整
     * 像素，消除亚像素相位彩票——不吸附时同一字形不同落点（累进步进
     * 的分数 advance/变换平移）覆盖率各异、笔画浓淡随位置漂移。吸附
     * 后扫描范围 first/last 取整边语义不变，只是落点稳定。 */
    originX = (float)painter8x16FloorInt(originX + 0.5f);
    originY = (float)painter8x16FloorInt(originY + 0.5f);
#endif
    firstX = painter8x16FloorInt(originX);
    lastX = painter8x16CeilInt(originX + glyphWidth) - 1;
    if (italicShear != 0.0f)
    {
        /* 斜体合成：顶右角右移 shear*字高，x 扫描范围随之外扩（本扩展
         * 依赖已赋值的 originX——此前误置于赋值前，既是一次未初始化
         * 读（C4700）又随即被下方重算覆盖成死代码）。 */
        lastX = painter8x16CeilInt(originX + glyphWidth +
                                   italicShear * glyphHeight) - 1;
    }
    firstY = painter8x16FloorInt(originY);
    lastY = painter8x16CeilInt(originY + glyphHeight) - 1;
    /* 避免字形在设备外时逐像素走完整个巨大坐标范围。 */
    if (firstX < 0) firstX = 0;
    if (firstY < 0) firstY = 0;
    if (lastX >= XImage_width(painter->m_image))
        lastX = XImage_width(painter->m_image) - 1;
    if (lastY >= XImage_height(painter->m_image))
        lastY = XImage_height(painter->m_image) - 1;
    for (y = firstY; y <= lastY; ++y)
    {
        int pixelX;
        for (pixelX = firstX; pixelX <= lastX; ++pixelX)
        {
            float gx = (float)pixelX - originX;
            float coverage;
            if (italicShear != 0.0f)
                gx -= italicShear * ((float)baselineY - (float)y);
            coverage = painter8x16GlyphCoverage(
                glyph, table, gx, (float)y - originY, scale);
            unsigned alpha;
            if (coverage <= 0.0f)
                continue;
            if (coverage > 1.0f)
                coverage = 1.0f;
            alpha = contrastLut[(unsigned)(coverage * 255.0f + 0.5f)];
            if (alpha != 0u)
                painterRaster_putPixel(painter, pixelX, y,
                                        painterApplyOpacityByte(effective,
                                                                 (uint8_t)alpha));
        }
    }
}

/**
 * @brief      逐运行段绘制一个 8x16 字形（放大时默认使用覆盖率抗锯齿）。
 * @param painter 绘制器指针（非空，文本 API 入口已校验设备）。
 * @param x 缩放后字形左上角 X。
 * @param baselineY 缩放后基线 Y（字形顶部 = baselineY - ASCENT*scale）。
 * @param color ARGB32 颜色。
 * @param glyph 连续行位图数据，每行 table->m_rowBytes 字节。
 * @param scale 按目标字号计算的实际缩放因子。
 */
static void painter8x16DrawGlyphScaled(XPainter* painter, int x,
                                       int baselineY, uint32_t color,
                                       const unsigned char* glyph, float scale,
                                       const PainterBitmapFontTable* table,
                                       const XFontGlyphDsc* dsc)
{
    int row;
    int width;
    int height;
    if (!painter || !glyph || !table)
        return;
    width = painter8x16Metric(dsc ? dsc->box_w : table->m_width, scale);
    height = painter8x16Metric(dsc ? dsc->box_h : table->m_height, scale);
    /* 字形级裁剪早退：字形盒（平移到设备坐标）与有效裁剪（painter
       裁剪 + 表面裁剪）完全不相交时跳过全部行扫描与 fillRect 派发。
       此前裁剪外的字形仍逐行空走（文本密集页面的每帧固定开销）。 */
    {
        XImageTransform transform;
        float gx0 = (float)x;
        float gy0 = (float)baselineY -
                    painter8x16Metric((dsc ? dsc->box_h : table->m_height) +
                                          (dsc ? dsc->ofs_y : 0),
                                      scale);
        float gx1 = gx0 + (float)width;
        float gy1 = gy0 + (float)height;
        /* §8.0g11：italic 顶部右移 shear*字高，字形盒右缘随之扩大。 */
        if (XFont_italic(&painter->m_state.m_font))
            gx1 += XPAINTER_SYNTHETIC_ITALIC_SHEAR *
                   (float)(baselineY - (int)gy0) * 1.0f;
        float tx = 0.0f;
        float ty = 0.0f;
        int isTranslation = painterEffectiveTransform(&painter->m_state,
                                                      &transform) &&
                            (painterMatrixIsIdentity(&transform) ||
                             painterMatrixTranslation(&transform, &tx, &ty));
        if (isTranslation)
        {
            XRect cell;
            int have;
            cell.x = (int)(gx0 + tx);
            cell.y = (int)(gy0 + ty);
            cell.width = (int)(gx1 - gx0) + 1;
            cell.height = (int)(gy1 - gy0) + 1;
            have = cell.width > 0 && cell.height > 0;
#if XPAINTER_CLIP_ON
            if (have && painter->m_state.m_hasClip)
            {
                XRect t = XRect_intersected(&cell,
                                            &painter->m_state.m_clipRect);
                have = t.width > 0 && t.height > 0;
            }
            if (have && g_surfaceClipActive &&
                painter->m_image == g_surfaceClipImage)
            {
                XRect t2 = XRect_intersected(&cell, &g_surfaceClipRect);
                have = t2.width > 0 && t2.height > 0;
            }
#endif /* XPAINTER_CLIP_ON */
            if (!have)
                return;
        }
    }
#if XPAINTER_BACKGROUND_ON && XPAINTER_BRUSH_ON
    /* Qt 的 OpaqueMode 会先以 background() 画刷覆盖字形单元，再绘制
       字形前景。嵌入式点阵字体没有复杂 glyph bounds，因此按完整 8x16
       单元填充；渐变背景使用其基色，保持固定成本。 */
    if (painter->m_state.m_backgroundMode == XPainterBackgroundMode_Opaque &&
        painter->m_state.m_backgroundBrush.m_style != XPainterBrushStyle_NoBrush)
    {
        XRect backgroundRect;
        backgroundRect.x = x;
        backgroundRect.y = baselineY - painter8x16Metric(
                                      (dsc ? dsc->box_h : table->m_height) +
                                          (dsc ? dsc->ofs_y : 0),
                                      scale);
        backgroundRect.width = painter8x16Metric(
            dsc ? dsc->box_w : table->m_width, scale);
        backgroundRect.height = painter8x16Metric(
            dsc ? dsc->box_h : table->m_height, scale);
        XPainter_fillRect(painter, &backgroundRect,
                          painter->m_state.m_backgroundBrush.m_color);
    }
#endif /* XPAINTER_BACKGROUND_ON && XPAINTER_BRUSH_ON */
    if ((table->m_bpp > 1 || fabsf(scale - 1.0f) > 0.0001f) &&
        painter8x16CanAntialias(painter))
    {
        painter8x16DrawGlyphAntialiased(painter, x, baselineY, color,
                                         glyph, scale, table, dsc);
        return;
    }
    {
        /* §8.0g11 斜体合成：基线不动、逐行右移 shear*(基线-行) 像素
           （行 y 越小越靠上，偏移越大）。 */
        const float italicShear =
            XFont_italic(&painter->m_state.m_font)
                ? XPAINTER_SYNTHETIC_ITALIC_SHEAR : 0.0f;
    for (row = 0; row < (dsc ? dsc->box_h : table->m_height); ++row)
    {
        unsigned bits = 0u;
        int col = 0;
        for (col = 0; col < (dsc ? dsc->box_w : table->m_width); ++col)
        {
            int value = painter8x16MaskValue(glyph, table, col, row);
            if (value >= (table->m_bpp > 1
                              ? (1 << (table->m_bpp - 1)) : 1))
                bits |= 1u << col;
        }
        if (bits == 0u)
            continue;
        col = 0;
        while (col < (dsc ? dsc->box_w : table->m_width))
        {
            int runStart = -1;
            int runLen = 0;
            /* 合并连续置位像素为一个填充矩形（位 0 为最左像素）。 */
            while (col < (dsc ? dsc->box_w : table->m_width) &&
                   (bits & (1u << col)) != 0u)
            {
                if (runStart < 0) runStart = col;
                ++runLen;
                ++col;
            }
            if (runStart >= 0)
            {
                XRect r;
                {
                     int left = x + painter8x16Edge(runStart +
                                     (dsc ? dsc->ofs_x : 0), scale);
                     int right = x + painter8x16Edge(runStart + runLen +
                                      (dsc ? dsc->ofs_x : 0), scale);
                    r.x = left;
                    r.y = baselineY - painter8x16Metric(
                                      (dsc ? dsc->box_h : table->m_height) +
                                          (dsc ? dsc->ofs_y : 0),
                                      scale) +
                          painter8x16Edge(row, scale);
                    r.width = right - left;
                    r.height = painter8x16Edge(row + 1, scale) -
                               painter8x16Edge(row, scale);
                    /* §8.0g11 斜体合成：基线不动、行越高右移越多。 */
                    if (italicShear != 0.0f)
                        r.x += (int)(italicShear *
                                     (float)(baselineY - r.y) + 0.5f);
                }
                XPainter_fillRect(painter, &r, color);
            }
             if (col < (dsc ? dsc->box_w : table->m_width))
                ++col; /* 跳过 0 位 */
        }
    }
    } /* §8.0g11 italicShear 作用域块闭合 */
}

/* ---------- 内置点阵字库表（字体由 XFont 的 family 选择） ---------- */

/** @brief 内置点阵字库数据描述（后续新增字库只需在表中追加）。 */
/** @brief 由 XFont 选择点阵字库及其度量（未知 family 回退默认字库）。 */
/* 字体度量表记忆（对齐 Qt QFontEngine 的「度量算一次」层）：
   painterBitmapFontBuild 每次都要虚调用 info_base 并为取代表宽度
   解码一次 'M' 字形；同一字体的结果恒定。按（face 指针 + 影响
   度量的标量字段）记忆最近 4 个表，drawText/textWidth 等入口免
   重复解码。绘制固定单线程，文件级状态即可。 */
typedef struct PainterFontTableMemo
{
    const XFontFace* m_face;       /**< 字库 face（身份锚点）。 */
    double m_pointSizeF;           /**< 影响度量的 XFont 标量字段。 */
    int m_pixelSize;
    int m_weight;
    int m_style;
    int m_stretch;
    int m_hintingPreference;
    PainterBitmapFontTable m_table; /**< 记忆的度量表。 */
    bool m_valid;
} PainterFontTableMemo;

static PainterFontTableMemo g_fontTableMemos[4];
static int g_fontTableMemoNext;
static PainterBitmapFontTable painterBitmapFontBuild(const XFont* font);

/** @brief 判断记忆项是否与当前字体命中（标量字段逐一比较）。 */
static bool painterFontTableMemoMatch(const PainterFontTableMemo* memo,
                                      const XFontFace* face,
                                      const XFont* font)
{
    if (!memo || !memo->m_valid || memo->m_face != face || !font)
        return false;
    return memo->m_pointSizeF == font->m_pointSizeF &&
           memo->m_pixelSize == font->m_pixelSize &&
           memo->m_weight == font->m_weight &&
           memo->m_style == font->m_style &&
           memo->m_stretch == font->m_stretch &&
           memo->m_hintingPreference == (int)font->m_hintingPreference;
}

/**
 * @brief      取字体的位图/轮廓布局度量表（带记忆）。
 * @details    对齐 Qt：QFontEngine 实例缓存在 QFontCache 里，度量
 *             字段只在引擎创建时计算一次。此处以 4 槽轮转记忆最近
 *             使用的度量表，命中时免去 info_base 虚调用与 'M' 字形
 *             解码（文本密集页每次 drawText 都会发生）。
 */
static PainterBitmapFontTable painterBitmapFont(const XFont* font)
{
    PainterBitmapFontTable table;
    const XFontFace* face;
    int i;
    if (!font) return painterBitmapFontBuild(font);
    face = XFont_face(font);
    for (i = 0; i < (int)(sizeof(g_fontTableMemos) /
                          sizeof(g_fontTableMemos[0])); ++i)
    {
        if (painterFontTableMemoMatch(&g_fontTableMemos[i], face, font))
            return g_fontTableMemos[i].m_table;
    }
    table = painterBitmapFontBuild(font);
    {
        PainterFontTableMemo* memo =
            &g_fontTableMemos[g_fontTableMemoNext];
        g_fontTableMemoNext = (g_fontTableMemoNext + 1) &
                              (int)(sizeof(g_fontTableMemos) /
                                    sizeof(g_fontTableMemos[0]) - 1u);
        memo->m_face = face;
        memo->m_pointSizeF = font->m_pointSizeF;
        memo->m_pixelSize = font->m_pixelSize;
        memo->m_weight = font->m_weight;
        memo->m_style = font->m_style;
        memo->m_stretch = font->m_stretch;
        memo->m_hintingPreference = (int)font->m_hintingPreference;
        memo->m_table = table;
        memo->m_valid = true;
    }
    return table;
}

void XPainter_fontTableMemosInvalidate(void)
{
    /* DPI/dpr 变化消费者的第一站（先清表、后全窗口 updateRect）：记忆键
       只含字体标量字段不含 DPI，屏幕口径变化后旧表全部失配失效。置
       m_valid=false 即可——槽位在下次 painterBitmapFont 未命中时按轮转
       覆盖，无需清 face 指针（悬挂风险不存在：face 由字库静态持有）。 */
    int i;
    for (i = 0; i < (int)(sizeof(g_fontTableMemos) /
                          sizeof(g_fontTableMemos[0])); ++i)
        g_fontTableMemos[i].m_valid = false;
    /* 文本加深 LUT 同为 dpr 消费者：跨屏拖动/缩放变更后按新 dpr 分档
       重建（分档键=painter 状态 DPR，painterTextBoostBand 注；本失效
       与 painterTextContrastLut 内的分档比对双闸，此处仅失效）。 */
    g_textContrastLutReady = false;
}

int XPainter_fontPixelSizeForScreen(const XScreen* screen, double pointSize)
{
    const XScreen* s;
    float dpi;
    if (pointSize <= 0.0) return 0;
#if XSCREEN_ON
    /* F3 桌面守卫：dpr<=1 的屏恒 96，无视 logicalDpi 上报值（posix
       Xft.dpi=120/144、win32 LOGPIXELS 虚拟化环境逐位保持现行为）。
       安卓定版 logicalDpi 恒 96、密度唯一载体是 dpr，物理放大由平台
       present 层承担——本函数在全定版平台下与写死 96 等值。 */
    s = screen ? screen : XScreen_primaryScreen();
    dpi = (s && XScreen_devicePixelRatio(s) > 1.0f)
              ? XScreen_logicalDotsPerInch(s)
              : 96.0f;
    if (dpi <= 0.0f) dpi = 96.0f;
#else
    (void)screen;
    dpi = 96.0f;
#endif /* XSCREEN_ON */
    return (int)(pointSize * ((double)dpi / 72.0) + 0.5);
}

int XPainter_fontPixelSize(double pointSize)
{
    return XPainter_fontPixelSizeForScreen(NULL, pointSize);
}

static PainterBitmapFontTable painterBitmapFontBuild(const XFont* font)
{
    PainterBitmapFontTable table;
    XFontFaceInfo faceInfo;
    const XFontFace* face;
    XMemset(&table, 0, sizeof(table));
    face = XFont_face(font);
    XMemset(&faceInfo, 0, sizeof(faceInfo));
    if (face && XFontFace_info_base(face, font, &faceInfo) &&
        faceInfo.m_kind == XFontFace_Outline)
    {
        XFontOutlineGlyphMetrics metrics;
        XMemset(&metrics, 0, sizeof(metrics));
        /* Use a representative glyph for layout's tab/character width;
           actual advances are queried per codepoint below. */
        if (!XFontFace_loadOutlineGlyph_base(face, font, (uint32_t)'M',
                                             &metrics, NULL) ||
            metrics.advance <= 0)
            metrics.advance = faceInfo.m_outline.unitsPerEm / 2;
        table.m_width = metrics.advance;
        table.m_height = faceInfo.m_outline.ascent +
                         faceInfo.m_outline.descent +
                         faceInfo.m_outline.lineGap;
        table.m_ascent = faceInfo.m_outline.ascent;
        table.m_descent = faceInfo.m_outline.descent;
        table.m_unitsPerEm = faceInfo.m_outline.unitsPerEm;
        table.m_rowBytes = 0;
        table.m_bpp = 0; /* marks an outline table */
        return table;
    }
    if (face && faceInfo.m_kind == XFontFace_Bitmap)
    {
        table.m_width = faceInfo.m_bitmap.m_width;
        table.m_height = faceInfo.m_bitmap.m_height;
        table.m_ascent = faceInfo.m_bitmap.m_ascent;
        table.m_descent = faceInfo.m_bitmap.m_descent;
        table.m_rowBytes = faceInfo.m_bitmap.m_rowBytes;
        table.m_bpp = faceInfo.m_bitmap.m_bpp;
        table.m_unitsPerEm = 0;
    }
    return table;
}

/** @brief 字体「目标像素字号」的唯一换算点（缩放因子与字体度量共用）。
 *  @details 轮廓表：XFont 的像素字号；未设（<=0）时按点字号经
 *           XPainter_fontPixelSize 换算（DPI 守卫在彼处），再兜底 upem；
 *           点阵表：像素字号，未设取表行高。XPainter_maxCharAdvance 需要
 *           同一像素字号交给 XFontFt 的家族槽（XCore 字体模块不反查
 *           XGui 的 pt→px 换算）。
 *  @param font  字体属性对象。
 *  @param table 已经 painterBitmapFont 解析的度量表（可 NULL）。
 *  @return 目标像素字号（>0；无字体时可能 0）。 */
static int painterTargetPixelSize(const XFont* font,
                                  const PainterBitmapFontTable* table)
{
    int target = XFont_pixelSize(font);
#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
    if (table && table->m_bpp == 0 && table->m_unitsPerEm > 0)
    {
        if (target <= 0)
        {
            /* 唯一换算点（DPI 定版）：此前此处与 XTextEdit.c 各持一份
               写死 96/72 的拷贝，现统一走公共入口（含 F3 桌面守卫）——
               dpr=1 桌面仍走 96 分支逐位等值。 */
            double pointSize = XFont_pointSizeF(font);
            if (pointSize > 0.0)
                target = XPainter_fontPixelSize(pointSize);
        }
        if (target <= 0)
            target = table->m_unitsPerEm;
        return target;
    }
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */
    if (target <= 0) target = table ? table->m_height : 0;
    return target;
}

/** @brief 由 XFont_setPixelSize() 计算实际位图缩放因子。 */
static float painterBitmapScaleForTable(const XFont* font,
                                        const PainterBitmapFontTable* table)
{
    int target = painterTargetPixelSize(font, table);
#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
    if (table && table->m_bpp == 0 && table->m_unitsPerEm > 0)
        return (float)target / (float)table->m_unitsPerEm;
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */
    return (float)target / (float)(table && table->m_height > 0
                                       ? table->m_height : 1);
}

/* 缺字形 ASCII 代理（统一字体回退链的最后一环）：内置 XFontOutlineCommon
   仅覆盖 ASCII + GB2312 汉字全集（符号区未收录），全角标点/破折号/箭头等
   此前表现是 M 宽空白占位不画（advance 有、墨迹无）。本表把常用缺字形
   码点映射到字库必有的 ASCII 代理字形（对标 Qt 无候选字体做字形合并时
   的可见回退）；调用方必须先用原码点查字库、失败才落到这里——外挂系统
   字库收录这些字形时不受影响。代理仍未收录的码点维持既有空白占位口径。 */
static uint32_t painterGlyphProxyCodepoint(uint32_t cp)
{
    /* 全角 ASCII 形态（＃Ａｚ　！＂…）整体平移映射，覆盖 FF01-FF5E。 */
    if (cp >= 0xFF01u && cp <= 0xFF5Eu)
        return cp - 0xFEE0u;
    /* 圆序号 ①-⑨ 代理数字。 */
    if (cp >= 0x2460u && cp <= 0x2468u)
        return cp - 0x2460u + (uint32_t)'1';
    switch (cp)
    {
        /* CJK 标点/括号。 */
        case 0x3001u: return (uint32_t)',';   /* 、 */
        case 0x3002u: return (uint32_t)'.';   /* 。 */
        case 0x300Au: return (uint32_t)'<';   /* 《 */
        case 0x300Bu: return (uint32_t)'>';   /* 》 */
        case 0x300Cu: return (uint32_t)'[';   /* 「 */
        case 0x300Du: return (uint32_t)']';   /* 」 */
        case 0x3010u: return (uint32_t)'[';   /* 【 */
        case 0x3011u: return (uint32_t)']';   /* 】 */
        /* 破折号/连接号（U+2010-U+2015 统一代理连字符）。 */
        case 0x2010u:
        case 0x2011u:
        case 0x2012u:
        case 0x2013u:
        case 0x2014u:
        case 0x2015u: return (uint32_t)'-';
        /* 曲引号。 */
        case 0x2018u:
        case 0x2019u: return (uint32_t)'\'';
        case 0x201Cu:
        case 0x201Du: return (uint32_t)'"';
        /* 省略号/项目符号/间隔号。 */
        case 0x2022u:
        case 0x2026u:
        case 0x00B7u: return (uint32_t)'.';
        /* 箭头（ASCII 尖括号近似）。 */
        case 0x2190u: return (uint32_t)'<';
        case 0x2191u: return (uint32_t)'^';
        case 0x2192u: return (uint32_t)'>';
        case 0x2193u: return (uint32_t)'v';
        /* 常用符号单字形代理。 */
        case 0x00A7u: return (uint32_t)'S';   /* § */
        case 0x00D7u: return (uint32_t)'x';   /* × */
        case 0x2212u: return (uint32_t)'-';   /* − */
        case 0x2248u: return (uint32_t)'~';   /* ≈ */
        default: return cp;
    }
}

#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
/** @brief FT 小字号「免 hint」档位查询（字形各缓存键档位位的取值源）。
 *  @details XFONT_FT_ON 全链路转发 XFontFt_noHintTierForFace（与
 *           XFontFt.c slotLoadGlyph 单源判档，阈值改动加载档与键位
 *           永不漂移）；FT 全关档档位恒 false——无 FT hint 分档即无
 *           档位语义，键位恒 0（与补齐前的旧键逐位一致）。消费点：
 *           alpha/路径缓存键 bit29（painterOutlineCacheKey）与步进
 *           缓存键 bit0（painterGlyphScaleKey，数值域 ×2 留位——
 *           复审修订：upem 非 2 幂时 scale*65536 可为奇，bit0 不可
 *           直 OR）。定义在
 *           XFONT_OUTLINE_ON && XPAINTER_PATH_ON 守卫域——与全部
 *           消费点同域（步进缓存不随轮廓缓存开关裁剪）。 */
static bool painterGlyphHintTier(const XFontFace* face, float scale)
{
#if XFONT_FT_ON
    return XFontFt_noHintTierForFace(face, scale);
#else
    (void)face; (void)scale;
    return false;
#endif
}

typedef struct PainterOutlinePathSink
{
    XPainterPath* m_path;
    float m_originX;
    float m_baselineY;
    float m_scale;
    float m_shear;          /**< §8.0g11 斜体合成倾斜系数（0=关；对标
                                 Qt 合成斜体 shear，右倾约 1/5 字高）。 */
    bool m_gridFit;         /* 网格对齐旋钮（XFONT_TEXT_GRIDFIT）：笔点
                               原点与非曲线端点吸附到整像素；控制点保持
                               亚像素。每个实例化点都必须显式赋值。 */
} PainterOutlinePathSink;

/* §8.0g11：shear 变换在 outline 坐标（y 向上为正的字体空间）应用——
   x' = x + shear*(y-fontAscent 参考线) 等价于屏幕坐标 x' = x + shear*
   (baselineY - y_screen)；此处用屏幕 Y 一次性算偏移最直观。 */
static float painterOutlineShearX(const PainterOutlinePathSink* sink,
                                  float x, float screenY)
{
    float base = sink->m_originX + x * sink->m_scale;
    if (sink->m_shear == 0.0f) return base;
    return base + sink->m_shear * (sink->m_baselineY - screenY);
}

/* XFONT_TEXT_GRIDFIT 辅助：X 吸附到光栅化器的像素网格。扫描光栅化器
   把像素列 n 视作 [n-0.5, n+0.5)，实芯列需要半整数边缘：吸附到
   round(v-0.5)+0.5。合成斜体 shear 激活时跳过（每行 shear 偏移量
   保持由行坐标取值，而非自身被圆整）。m_gridFit=false 时逐位恒等。
   Y 对齐在 painterOutlineGridFitStrokesY()：对成品路径运行，把每条
   横画的上下两边配对吸附，使笔画宽度在圆整后存活（见其注释）。 */
static float painterOutlineSnapX(const PainterOutlinePathSink* sink,
                                 float v)
{
    return (sink->m_gridFit && sink->m_shear == 0.0f)
               ? roundf(v - 0.5f) + 0.5f
               : v;
}

static float painterOutlineY(const PainterOutlinePathSink* sink, float y)
{
    return sink->m_baselineY - y * sink->m_scale;
}

/* gridfit 时把刚追加端点的设计 x（吸附前设备坐标）存入该元素空闲的
 * m_x2 字段（所有类型的 m_x2 恒为零、无语义），供 gridFitStrokesY 的
 * 塌缩竖笔修复遍读取设计位置；m_x2 写入仅发生在 gridfit 路径。 */
static void painterOutlineStashDesignX(XPainterPath* path, float designX)
{
    if (path && path->m_elementCount > 0)
        path->m_elements[path->m_elementCount - 1].m_x2 = designX;
}

static bool painterOutlineMoveTo(void* userData, float x, float y)
{
    PainterOutlinePathSink* sink = (PainterOutlinePathSink*)userData;
    float sy;
    float sx;
    bool ok;
    if (!sink || !sink->m_path) return false;
    sy = painterOutlineY(sink, y);
    sx = painterOutlineShearX(sink, x, sy);
    ok = XPainterPath_moveTo(sink->m_path,
                             painterOutlineSnapX(sink, sx), sy);
    if (ok && sink->m_gridFit && sink->m_shear == 0.0f)
        painterOutlineStashDesignX(sink->m_path, sx);
    return ok;
}

static bool painterPathAppendElt(XPainterPath* self,
                                 XPainterPathElementType type, float x1,
                                 float y1, float x2, float y2, float x3,
                                 float y3);

static bool painterOutlineLineTo(void* userData, float x, float y)
{
    PainterOutlinePathSink* sink = (PainterOutlinePathSink*)userData;
    float sy;
    float sx;
    float snappedX;
    float lastX;
    float lastY;
    bool ok;
    if (!sink || !sink->m_path) return false;
    sy = painterOutlineY(sink, y);
    sx = painterOutlineShearX(sink, x, sy);
    snappedX = painterOutlineSnapX(sink, sx);
    /* 网格对齐零长段保留（2026-10-08 真屏 12px「即」右卩蒸发根修）：
       sub-1px 竖笔两缘独立 X 吸附后撞同一半整列（设计 [13.008,13.896]
       → [13.5,13.5]），公共 lineTo 的同点守卫把第二条缘静默吞掉——
       塌缩竖笔修复遍（pass6）因此只见单点内缘簇，把竖笔修成斜墙而
       蒸发（XGUI_TEXT_GRIDFIT=0 对照竖笔存活）。design x 互异（>=0.3px
       聚类阈）时该点是修复遍必需的对侧缘证据：绕过同点守卫直接追加
       零长元素（coverage 面积恒 0，不影响任何无 gridfit 消费路径；
       stash 使修复遍能取回完整两簇，恢复竖直右缘）。 */
    lastX = (sink->m_path->m_elementCount > 0)
                ? sink->m_path->m_elements[sink->m_path->m_elementCount - 1]
                      .m_x1
                : 0.0f;
    lastY = (sink->m_path->m_elementCount > 0)
                ? sink->m_path->m_elements[sink->m_path->m_elementCount - 1]
                      .m_y1
                : 0.0f;
    static int zeroLenKeeper = -1;
    if (zeroLenKeeper < 0)
    {
        const char* zv = XSystem_environment("XGUI_PASS6_ZEROLEN");
        zeroLenKeeper = (zv && zv[0] == '0' && zv[1] == '\0') ? 0 : 1;
    }
    if (zeroLenKeeper &&
        sink->m_gridFit && sink->m_shear == 0.0f &&
        sink->m_path->m_elementCount > 0 &&
        snappedX == lastX && sy == lastY &&
        fabsf(sx - (sink->m_path->m_elements[sink->m_path->m_elementCount - 1].m_x2)) >= 0.3f)
    {
        ok = painterPathAppendElt(sink->m_path,
                                  XPainterPathElement_LineTo,
                                  snappedX, sy, 0.0f, 0.0f, 0.0f, 0.0f);
        if (!ok) return false;
        sink->m_path->m_currentX = snappedX;
        sink->m_path->m_currentY = sy;
        painterOutlineStashDesignX(sink->m_path, sx);
        return true;
    }
    ok = XPainterPath_lineTo(sink->m_path, snappedX, sy);
    if (ok && sink->m_gridFit && sink->m_shear == 0.0f)
        painterOutlineStashDesignX(sink->m_path, sx);
    return ok;
}

static bool painterOutlineQuadTo(void* userData, float cx, float cy,
                                 float x, float y)
{
    PainterOutlinePathSink* sink = (PainterOutlinePathSink*)userData;
    float scy;
    float sy;
    float sx;
    bool ok;
    if (!sink || !sink->m_path) return false;
    /* Control point stays fractional; only the on-curve endpoint snaps. */
    scy = painterOutlineY(sink, cy);
    sy = painterOutlineY(sink, y);
    sx = painterOutlineShearX(sink, x, sy);
    ok = XPainterPath_quadTo(sink->m_path,
                             painterOutlineShearX(sink, cx, scy), scy,
                             painterOutlineSnapX(sink, sx), sy);
    if (ok && sink->m_gridFit && sink->m_shear == 0.0f)
        painterOutlineStashDesignX(sink->m_path, sx);
    return ok;
}

static bool painterOutlineCubicTo(void* userData, float c1x, float c1y,
                                  float c2x, float c2y, float x, float y)
{
    PainterOutlinePathSink* sink = (PainterOutlinePathSink*)userData;
    float sc1y;
    float sc2y;
    float sy;
    float sx;
    bool ok;
    if (!sink || !sink->m_path) return false;
    /* Both control points stay fractional; only the endpoint snaps. */
    sc1y = painterOutlineY(sink, c1y);
    sc2y = painterOutlineY(sink, c2y);
    sy = painterOutlineY(sink, y);
    sx = painterOutlineShearX(sink, x, sy);
    ok = XPainterPath_cubicTo(sink->m_path,
                              painterOutlineShearX(sink, c1x, sc1y), sc1y,
                              painterOutlineShearX(sink, c2x, sc2y), sc2y,
                              painterOutlineSnapX(sink, sx), sy);
    if (ok && sink->m_gridFit && sink->m_shear == 0.0f)
        painterOutlineStashDesignX(sink->m_path, sx);
    return ok;
}

static bool painterOutlineClose(void* userData)
{
    PainterOutlinePathSink* sink = (PainterOutlinePathSink*)userData;
    return sink && sink->m_path && XPainterPath_closeSubpath(sink->m_path);
}

/* Keep the element allocation of the largest glyph in a text run. */
static void painterOutlinePathReset(XPainterPath* path)
{
    if (!path) return;
    path->m_elementCount = 0;
    path->m_currentX = 0.0f;
    path->m_currentY = 0.0f;
    path->m_subpathStartX = 0.0f;
    path->m_subpathStartY = 0.0f;
    path->m_requireMoveTo = false;
}

/**
 * @brief      按 XFont 轮廓 provider 构建字形路径（设备坐标，含原点偏移）。
 * @details    缓存开启与关闭的构建路径共用本函数；缓存条目以 (0,0) 为
 *             原点保存用户空间路径，GPU 字形光栅也复用同一构建入口。
 */
/* gridFit: XFONT_TEXT_GRIDFIT grid snapping for the SW AA text path only.
   Every other caller (outline path cache build, GPU glyph raster) must
   pass false so cached/stored geometry stays bitwise unchanged. */

/* [outline 负缓存 2026-10-31] (face, cp) 级「轮廓不可构建」直映负缓存。
 * 背景：紧凑点阵字库未覆盖的码点（ASCII/符号等）走 outline 路径；当
 * outline 面未装上（FT resolve failed → falling back to bitmap）或字形
 * 缺失时，每次构建都是注定失败的完整 FT resolve + 路径构建尝试，且该
 * 失败是 (face, cp) 级**静态事实**（与 scale/origin/shear/gridFit 无关，
 * 失败发生在字形加载层而非几何层）。无缓存时输出区每个字形每帧各试
 * 一次：实测万字号输出区 paint 达 500-1070ms/帧（1-2fps），事件循环被
 * 占满 → CPU 常驻 80%、拖动窗口巨卡、输出区显示跟不上。
 * 键含 face 指针：运行期换 face 后旧负条目自然失配（键不命中即重建）。
 * 正结果不缓存——正路径构建属逐次正常开销，GPU 字形光栅另有图集缓存。 */
#define XPAINTER_OUTLINE_NEG_CACHE_SIZE 1024
typedef struct XPainterOutlineNegKey
{
    const void* m_face;
    uint32_t m_cp;
    uint32_t m_pad;
} XPainterOutlineNegKey;
static XPainterOutlineNegKey
    xpainter_outlineNegCache[XPAINTER_OUTLINE_NEG_CACHE_SIZE];

static bool painterOutlineBuildPathUncached(
    const XFontFace* face, const XFont* font,
    uint32_t codepoint, float scale,
    float originX, float baselineY,
    XPainterPath* path,
    XFontOutlineGlyphMetrics* metrics,
    float shear, bool gridFit);

static bool painterOutlineBuildPath(
    const XFontFace* face, const XFont* font,
    uint32_t codepoint, float scale,
    float originX, float baselineY,
    XPainterPath* path,
    XFontOutlineGlyphMetrics* metrics,
    float shear, bool gridFit)
{
    size_t slot;
    XPainterOutlineNegKey key;
    bool ok;
    if (!face || !font)
        return painterOutlineBuildPathUncached(
            face, font, codepoint, scale, originX, baselineY, path,
            metrics, shear, gridFit);
    slot = ((size_t)face >> 4) * 2654435761u + codepoint * 40503u;
    slot %= XPAINTER_OUTLINE_NEG_CACHE_SIZE;
    key.m_face = face;
    key.m_cp = codepoint;
    key.m_pad = 0;
    if (xpainter_outlineNegCache[slot].m_face == face &&
        xpainter_outlineNegCache[slot].m_cp == codepoint)
    {
        /* 负缓存命中：保持与未命中失败相同的契约（path 已初始化、
         * metrics 已清零），调用方失败分支无需区分。 */
        XPainterPath_init(path);
        XMemset(metrics, 0, sizeof(*metrics));
        return false;
    }
    ok = painterOutlineBuildPathUncached(
        face, font, codepoint, scale, originX, baselineY, path,
        metrics, shear, gridFit);
    if (!ok)
        xpainter_outlineNegCache[slot] = key;
    return ok;
}

static bool painterOutlineBuildPathUncached(
    const XFontFace* face, const XFont* font,
                                    uint32_t codepoint, float scale,
                                    float originX, float baselineY,
                                    XPainterPath* path,
                                    XFontOutlineGlyphMetrics* metrics,
                                    float shear, bool gridFit)
{
    PainterOutlinePathSink context;
    XFontOutlineSink sink;
    if (!face || !path || !metrics || !(scale > 0.0f) ||
        !isfinite(scale))
        return false;
    XPainterPath_init(path);
    context.m_path = path;
    context.m_originX = originX;
    context.m_baselineY = baselineY;
    context.m_scale = scale;
    context.m_shear = shear;
    context.m_gridFit = gridFit;
    XMemset(&sink, 0, sizeof(sink));
    sink.userData = &context;
    sink.moveTo = painterOutlineMoveTo;
    sink.lineTo = painterOutlineLineTo;
    sink.quadTo = painterOutlineQuadTo;
    sink.cubicTo = painterOutlineCubicTo;
    sink.close = painterOutlineClose;
    XMemset(metrics, 0, sizeof(*metrics));
    /* P2.5 换点（§8）：经带字号载体的新槽 LoadOutlineGlyphScaled_base
       加载——FT（唯一轮廓实现）由家族槽按 px 闭合公式供 hinted 轮廓
       （度量/绘制同源）；无字号载体的 face 默认实现转发旧槽。 */
    if (!XFontFace_loadOutlineGlyphScaled_base(face, font, scale, codepoint,
                                               metrics, &sink))
    {
        /* 缺字形代理回退：原码点字库未收录时改画 ASCII 代理字形（见
           painterGlyphProxyCodepoint 注）；代理亦未收录才按缺字形失败
           返回。路径按原码点入缓存（键不变，数据自洽）。 */
        uint32_t proxy = painterGlyphProxyCodepoint(codepoint);
        if (proxy == codepoint)
        {
            XPainterPath_deinit(path);
            return false;
        }
        XPainterPath_deinit(path);
        XPainterPath_init(path);
        XMemset(metrics, 0, sizeof(*metrics));
        if (!XFontFace_loadOutlineGlyphScaled_base(face, font, scale, proxy,
                                                   metrics, &sink))
        {
            XPainterPath_deinit(path);
            return false;
        }
    }
    return true;
}

#if XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
typedef struct PainterOutlinePathCacheEntry
{
    const XFontFace* m_face;
    uint32_t m_codepoint;
    uint32_t m_scaleKey;
    uint32_t m_stamp;
    XFontOutlineGlyphMetrics m_metrics;
    XPainterPath m_path;
    bool m_valid;
} PainterOutlinePathCacheEntry;

static PainterOutlinePathCacheEntry g_outlinePathCache[
    XFONT_OUTLINE_CACHE_ENTRIES];
static uint32_t g_outlinePathCacheStamp;

static uint32_t painterOutlineScaleKey(float scale)
{
    double value;
    if (!(scale > 0.0f) || !isfinite(scale)) return 0u;
    value = (double)scale * 65536.0;
    if (value >= 4294967294.0) return 0xfffffffeu;
    return (uint32_t)(value + 0.5);
}

/* §8.0g11：italic 折进缓存键最高位（scaleKey 上限 0xfffffffe，最高位
   恒空）——outline 路径缓存与 alpha 缓存共用，斜体/正体字形自动隔离，
   缓存结构零改动。 */
/* bit29 携带 FT 小字号「免 hint」档位（2026-11-14 B-1 键位补齐）：
   取值走 painterGlyphHintTier→XFontFt_noHintTierForFace，与 XFontFt
   slotLoadGlyph 的加载档单源同式——同一 (face,scale) 下键位与实际
   FT_LOAD 档一致，不同 hint 档的字形永不共享条目；env/接管阈值运行期
   变更时跨阈值字号自动换键重光栅（此前三轮回退「文字大面积缺失」的
   同族成因）。守卫保证数值位到达 bit29（scale 通道 ≥ 8192；scale =
   px/unitsPerEm 是比例因子，对应真实设备 px ≥ 8192×upem——远不可
   达）时不再置位；outline 路径缓存传本次加载实际 scale，alpha 缓存
   传 rasterScale。 */
/* bit30 镜像 SW 文本网格对齐旋钮（XFONT_TEXT_GRIDFIT）：只有 SW AA
   alpha 位图缓存传入该旋钮，翻动旋钮等效该缓存冷启动；outline 路径
   缓存恒以 gridFit=false 构建。守卫保证 scaleKey 数值位到达 bit30
   （scale 通道 ≥ 16384，真实设备 px ≥ 16384×upem——远不可达）时
   不再置位；bit31 保留给斜体。
   bit28-27 携带合成粗体档位（0=关，1=半粗，2=粗），不同字重的
   coverage 位图永不混缓存；bit27 幅度守卫（2026-11-12）保证数值位
   < 2^27（scale < 2048px）才 OR 档位位——与 bit30 守卫同构，键契约
   统一为「数值域 [0, 2^27) 与元数据位域互不重叠」。 */
static uint32_t painterOutlineCacheKey(float scale, bool italic,
                                       bool gridFit, int boldTier,
                                       bool noHint)
{
    uint32_t key = painterOutlineScaleKey(scale);
    /* [2026-11-17 合并修复] 四个守卫必须**一律按纯数值域**判定：原实现把
     * 字重档位的幅度守卫放在 noHint(bit29)/gridFit(bit30) 旗标置位**之后**，
     * 于是守卫看到的是被旗标污染的键 ⇒ 缺省 XFONT_TEXT_GRIDFIT=1 时
     * bit30 恒置 ⇒ `key < 0x08000000u` 恒假 ⇒ **字重档位被静默丢弃** ⇒
     * 粗体与常规共用同一条 alpha/路径缓存条目（先画谁谁赢 ⇒ 字重串味）。
     * 本函数原注释已写明「档位判定最先做：此时 key 仍是纯数值位」——代码
     * 顺序与注释相悖。现改为：数值域单独留一份 numeric，所有幅度守卫按
     * numeric 判定，旗标统一在末尾 OR 上去。
     *   · noHint 守卫（numeric < 0x20000000）与 gridFit 守卫
     *     （numeric < 0x40000000）的判定结果与原顺序**逐位相同**
     *     （原顺序下 gridFit 看到的键至多含 bit29=0x20000000，
     *      仍 < 0x40000000）；
     *   · 字重档位守卫（numeric < 0x08000000）是本次修复点：病态
     *     ≥2048px 字号下档位位丢弃、失败模式收敛（≥2048px 常规键
     *     0x08000000 与 tier1 OR 后同键、tier2 撞 4096px 常规键＝跨字号
     *     串味）；真实 DPR（≤3）× 真实字号（数百 px 内）不可达该域，
     *     可达键逐位不变。远端 43da00a6 的同函数**无此守卫**（档位恒
     *     置位），本修复保留本地这道病态域保护但把它接对。 */
    uint32_t numeric = key;
    uint32_t flags = 0u;
    if (numeric != 0u && noHint && numeric < 0x20000000u) flags |= 0x20000000u;
    if (numeric != 0u && numeric < 0x40000000u && gridFit) flags |= 0x40000000u;
    if (numeric != 0u && numeric < 0x08000000u && (boldTier & 3u) != 0u)
        flags |= (uint32_t)(boldTier & 3u) << 27;
    if (numeric != 0u && italic) flags |= 0x80000000u;
    return numeric | flags;
}

/** @brief 字重 → 合成粗体档位（0=不粗体）。 */
static int painterBoldTierForWeight(int weight)
{
    if (weight >= XFont_Bold) return 2;
    if (weight >= XFont_DemiBold) return 1;
    return 0;
}

static PainterOutlinePathCacheEntry* painterOutlineCacheFind(
    const XFontFace* face, uint32_t codepoint, uint32_t scaleKey)
{
    int i;
    if (!face || scaleKey == 0u) return NULL;
    for (i = 0; i < XFONT_OUTLINE_CACHE_ENTRIES; ++i)
    {
        PainterOutlinePathCacheEntry* entry = &g_outlinePathCache[i];
        if (entry->m_valid && entry->m_face == face &&
            entry->m_codepoint == codepoint &&
            entry->m_scaleKey == scaleKey)
        {
            entry->m_stamp = ++g_outlinePathCacheStamp;
            return entry;
        }
    }
    return NULL;
}

static PainterOutlinePathCacheEntry* painterOutlineCacheSlot(void)
{
    PainterOutlinePathCacheEntry* slot = NULL;
    uint32_t oldest = UINT_MAX;
    int i;
    for (i = 0; i < XFONT_OUTLINE_CACHE_ENTRIES; ++i)
    {
        PainterOutlinePathCacheEntry* entry = &g_outlinePathCache[i];
        if (!entry->m_valid) return entry;
        if (entry->m_stamp < oldest)
        {
            oldest = entry->m_stamp;
            slot = entry;
        }
    }
    return slot;
}

static PainterOutlinePathCacheEntry* painterOutlineCacheLoad(
    const XFontFace* face, const XFont* font, uint32_t codepoint, float scale)
{
    PainterOutlinePathCacheEntry* entry;
    XPainterPath path;
    XFontOutlineGlyphMetrics metrics;
    /* [字重进缓存键 2026-11-11 + noHint 档位 2026-11-14 B-1]
     * 轮廓路径缓存的键此前恒用 boldTier=0，注释理由「bold works on the
     * coverage bitmap, not the path」——真 Bold 文件槽引入后不成立：粗体
     * 的路径来自**另一个字体文件**，与常规路径不同却共用一条缓存 ⇒
     * 先画先赢 ⇒ 粗体路径被常规路径顶替（字重串味的路径侧）。对标
     * Qt 6.8：字形缓存按字体引擎隔离，粗体与常规走不同引擎 ⇒ 不同
     * 缓存条目。此处把**真实字重档位**带进键（常规字体的键位不变，
     * 缓存行为零变化）；noHint=本缓存对应 FT 加载的实际档位（B-1）。 */
    uint32_t scaleKey = painterOutlineCacheKey(scale, font &&
                                               XFont_italic(font),
                                               false,
                                               painterBoldTierForWeight(
                                                   font ? XFont_weight(font)
                                                        : XFont_Normal),
                                               painterGlyphHintTier(
                                                   face, scale));
    if (!face || !face->m_family || !face->m_family[0] || scaleKey == 0u)
        return NULL;
    entry = painterOutlineCacheFind(face, codepoint, scaleKey);
    if (entry) return entry;
    /* gridFit=false: cache entries stay rooted at (0,0) unsnapped, so the
       path cache content and key bits are identical to legacy builds. */
    if (!painterOutlineBuildPath(face, font, codepoint, scale, 0.0f, 0.0f,
                                 &path, &metrics,
                                 font && XFont_italic(font)
                                     ? XPAINTER_SYNTHETIC_ITALIC_SHEAR
                                     : 0.0f,
                                 false))
        return NULL;
    entry = painterOutlineCacheSlot();
    if (!entry)
    {
        XPainterPath_deinit(&path);
        return NULL;
    }
    if (entry->m_valid)
        XPainterPath_deinit(&entry->m_path);
    entry->m_face = face;
    entry->m_codepoint = codepoint;
    entry->m_scaleKey = scaleKey;
    entry->m_stamp = ++g_outlinePathCacheStamp;
    entry->m_metrics = metrics;
    entry->m_path = path;
    entry->m_valid = true;
    return entry;
}
#endif /* XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0 */

/* ========== 字形缓存哈希（对齐 Qt 字形缓存的哈希查找） ========== */
/** @brief 计算字形缓存哈希：(face, 码点, scaleKey) 混合压缩。 */
static uint32_t painterGlyphCacheHash(const void* face, uint32_t codepoint,
                                      uint32_t scaleKey)
{
    uint32_t h = (uint32_t)(size_t)face;
    h ^= codepoint * 0x9E3779B1u;
    h ^= scaleKey * 0x85EBCA6Bu;
    h ^= h >> 15;
    h *= 0x2545F491u;
    h ^= h >> 13;
    return h;
}

/**
 * @brief      字形 alpha 覆盖图缓存的键口径开关与哈希。
 * @details    键历史：2026-10-09 页 0「与」/2026-10-26 真机首帧残缺两案
 *             实证「同键不同笔点位图互异」⇒ 笔点入键（后存者毒化先存
 *             者：命中方显示他实例字形，笔画错位/断裂，切页重绘恢复）。
 *             2026-10-31 复核终局：cacheable 路径笔点恒**整数**（x/
 *             baselineY 为 int 参数 + 整数平移门），整数笔点下 snap/
 *             配对/守卫链全部满足 roundf(pen+f) == pen+roundf(f) 与
 *             「阈值只比差值」，位图与笔点平移无关——XGUI_ALPHA_INVARIANCE
 *             探针在全量 autotest + 页 22 长文本负载实测同键异笔点
 *             **0 不一致**（真实字库全 CJK 覆盖），两毒化案在当前代码
 *             不复现。键默认剔除笔点（平移/滚动/缩放期不再整段重光
 *             栅）；XGUI_ALPHA_KEY_POS=1 一键回退笔点入键旧口径。
 */
static bool xpainter_alpha_key_pos_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGUI_ALPHA_KEY_POS");
        requested = value && value[0] == '1' && value[1] == '\0';
    }
    return requested;
}

static uint32_t painterGlyphCacheHashOrigin(const void* face,
                                            uint32_t codepoint,
                                            uint32_t scaleKey)
{
    return painterGlyphCacheHash(face, codepoint, scaleKey);
}

/** @brief 由缩放因子导出步进缓存键（与 painterOutlineScaleKey 同式，
 *         独立定义以便点阵路径（无轮廓缓存构建）也可复用）。
 *  @details bit0 携带 FT 免 hint 档位（2026-11-14 B-1 键位补齐；同日
 *           复审修订：数值域整体 ×2 进键）。依据一：FT 官方口径
 *           FT_LOAD_TARGET_LIGHT 把 advance 取整到整像素（freetype.h
 *           「Advance widths are rounded to integer values」，autofit
 *           light 同——afloader.c「『light』 mode uses integer advance
 *           widths」），NO_HINTING 保留小数 advance——两档步进可差
 *           1px，步进缓存必须同键分档。依据二（复审实锤，初版 bit0
 *           直 OR 方案作废）：painter 全链 scale = px/unitsPerEm（非
 *           整像素值，见本文件 drawTextItem/painterBitmapScaleForTable
 *           的 scale 算式），upem 非 2 幂时 scale*65536 本身可为奇——
 *           upem=1000、px=2 ⇒ 数值键 131（bit0=1），两档同键串档
 *           （真实域实测：15 组 upem × px 1..400 共 6000 组合中
 *           2042 组两档同键；upem=1000 小字号受害档 px=2/3/6/7/10/11）；
 *           ×2 后数值恒偶、
 *           bit0 对全 scale 域恒空，两档在任意字号下都不共享条目，
 *           无守卫无空窗。键值口径变更：数值通道 = round(scale*65536)
 *           ×2——步进缓存一次冷启动（纯性能备忘，未命中重算值不变，
 *           与 alpha/路径键「有 hint 档仅新增位」的等价口径不同，
 *           此为消除串档的必要代价，特此注明）。 */
static uint32_t painterGlyphScaleKey(float scale, bool noHint)
{
    double value;
    if (!(scale > 0.0f) || !isfinite(scale)) return 0u;
    value = (double)scale * 65536.0;
    /* 数值域 ×2 留出 bit0：预移位上界 0xfffffffe>>1 = 2147483647
       （超界饱和钳制；两档饱和键仍以 bit0 区分：
       0xfffffffe=有 hint / 0xffffffff=免 hint）。 */
    if (value >= 2147483647.0)
        return 0xfffffffeu | (noHint ? 1u : 0u);
    return ((uint32_t)(value + 0.5) << 1) | (noHint ? 1u : 0u);
}

/* 字形步进缓存（对齐 Qt QFontEngine 的 per-glyph glyph_metrics_t 层）：
   键（face, 码点, scaleKey）→ 像素步进。2 路组相联；命中免去
   XFontFace_loadOutlineGlyph_base / loadBitmapGlyph_base 的整字形
   解码——textWidth/cursorRect 等纯度量路径此前每字符每帧都解码。
   解码失败（-1）同样缓存，避免反复空探。绘制固定单线程。 */
typedef struct PainterGlyphAdvanceEntry
{
    const XFontFace* m_face; /**< 字库 face（身份锚点）。 */
    uint32_t m_codepoint;
    uint32_t m_scaleKey;
    /* [字重进步进缓存身份 2026-11-11] 粗体字的步进宽度与常规不同
       （真 Bold 走另一个字体文件），此前键不含字重 ⇒ 粗/常规共用一条
       步进条目 ⇒ 粗体字的排版宽度被常规值顶替（字重串味的度量侧）。
       对标 Qt 6.8：粗/常规不同字体引擎 ⇒ 度量互不共享。 */
    int      m_weight;
    uint32_t m_stamp;        /**< 组内 LRU。 */
    int m_advance;           /**< 像素步进；-1 = 解码失败（已缓存）。 */
    bool m_valid;
} PainterGlyphAdvanceEntry;

#define PAINTER_GLYPH_ADVANCE_SETS 1024
#define PAINTER_GLYPH_ADVANCE_WAYS 2

static PainterGlyphAdvanceEntry
    g_glyphAdvanceCache[PAINTER_GLYPH_ADVANCE_SETS *
                        PAINTER_GLYPH_ADVANCE_WAYS];
static uint32_t g_glyphAdvanceStamp;

/** @brief 查询步进缓存；命中返回 true 并写出步进。 */
static bool painterGlyphAdvanceCacheGet(const XFontFace* face,
                                        uint32_t codepoint, uint32_t scaleKey,
                                        int weight, int* outAdvance)
{
    PainterGlyphAdvanceEntry* set;
    int w;
    if (!face || scaleKey == 0u) return false;
    set = &g_glyphAdvanceCache[(painterGlyphCacheHash(face, codepoint,
                                                      scaleKey) %
                                PAINTER_GLYPH_ADVANCE_SETS) *
                               PAINTER_GLYPH_ADVANCE_WAYS];
    for (w = 0; w < PAINTER_GLYPH_ADVANCE_WAYS; ++w)
    {
        PainterGlyphAdvanceEntry* entry = &set[w];
        if (entry->m_valid && entry->m_face == face &&
            entry->m_codepoint == codepoint &&
            entry->m_scaleKey == scaleKey &&
            entry->m_weight == weight)
        {
            entry->m_stamp = ++g_glyphAdvanceStamp;
            *outAdvance = entry->m_advance;
            return true;
        }
    }
    return false;
}

/** @brief 写入步进缓存（写入组内最近最少使用的一路）。 */
static void painterGlyphAdvanceCachePut(const XFontFace* face,
                                        uint32_t codepoint, uint32_t scaleKey,
                                        int weight, int advance)
{
    PainterGlyphAdvanceEntry* set;
    PainterGlyphAdvanceEntry* victim = NULL;
    uint32_t oldest = UINT_MAX;
    int w;
    if (!face || scaleKey == 0u) return;
    set = &g_glyphAdvanceCache[(painterGlyphCacheHash(face, codepoint,
                                                      scaleKey) %
                                PAINTER_GLYPH_ADVANCE_SETS) *
                               PAINTER_GLYPH_ADVANCE_WAYS];
    for (w = 0; w < PAINTER_GLYPH_ADVANCE_WAYS; ++w)
    {
        PainterGlyphAdvanceEntry* entry = &set[w];
        if (!entry->m_valid) { victim = entry; break; }
        if (entry->m_stamp < oldest)
        {
            oldest = entry->m_stamp;
            victim = entry;
        }
    }
    if (!victim) return;
    victim->m_face = face;
    victim->m_codepoint = codepoint;
    victim->m_scaleKey = scaleKey;
    victim->m_weight = weight;
    victim->m_stamp = ++g_glyphAdvanceStamp;
    victim->m_advance = advance;
    victim->m_valid = true;
}

static int painterOutlineGlyphAdvance(const XFont* font, uint32_t cp,
                                      const PainterBitmapFontTable* table,
                                      float scale)
{
    XFontOutlineGlyphMetrics metrics;
    float value;
    const XFontFace* face = XFont_face(font);
    /* 档位与本次加载（loadOutlineGlyphScaled 内的 FT_LOAD）同源同参：
       scale 一致、face 一致 ⇒ 键位与实际加载档一致（2026-11-14 B-1）。 */
    uint32_t scaleKey = painterGlyphScaleKey(
        scale, painterGlyphHintTier(face, scale));
    int cached;
    if (painterGlyphAdvanceCacheGet(face, cp, scaleKey,
                                    font ? XFont_weight(font) : 0,
                                    &cached))
        return cached;
    if (!(XFontFace_loadOutlineGlyphScaled_base(face, font, scale, cp,
                                                &metrics, NULL) &&
          metrics.advance > 0))
    {
        /* 缺字形：先试 ASCII 代理字形步进（同绘制回退口径），代理亦
           失败清零按 M 宽空白占位（既有口径）。缓存按原码点记。 */
        uint32_t proxy = painterGlyphProxyCodepoint(cp);
        if (proxy == cp ||
            !XFontFace_loadOutlineGlyphScaled_base(face, font, scale, proxy,
                                                   &metrics, NULL))
            XMemset(&metrics, 0, sizeof(metrics));
    }
    if (metrics.advance > 0)
    {
        value = (float)metrics.advance * scale;
        cached = value < 1.0f ? 1 : (int)(value + 0.5f);
    }
    else
        cached = painter8x16Metric(table ? table->m_width : 0, scale);
    painterGlyphAdvanceCachePut(face, cp, scaleKey,
                                font ? XFont_weight(font) : 0, cached);
    return cached;
}

static bool painterPathBuildContours(const XPainterPath* path, float offsetX,
                                     float offsetY,
                                     PainterPathFillContour** outContours,
                                     int* outCount, int* outCapacity);
static void painterPathFillContoursFree(PainterPathFillContour** contours,
                                        int* count, int* capacity);


#if XFONT_GLYPH_ALPHA_CACHE_ON && XFONT_GLYPH_ALPHA_CACHE_ENTRIES > 0 && \
    XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
/* 轮廓字形灰度图缓存：光栅化覆盖率位图按（字库、码点、字号）复用。
   路径缓存（painterOutlineCacheLoad）只省去字库解码/路径搭建，轮廓
   拉直 + 4x4 抗锯齿覆盖率 + 每像素混合仍是每帧逐字形重复执行；灰度
   图缓存把光栅化结果整块复用，混合循环跳过覆盖率为 0 的像素。位图
   以笔点 (penX, baselineY) 为原点存放，仅接受单位/整数平移变换——
   小数平移会改变亚像素覆盖率，必须退回逐帧光栅。 */
typedef struct PainterGlyphAlphaCacheEntry
{
    const XFontFace* m_face;
    uint32_t m_codepoint;
    uint32_t m_scaleKey;
    uint32_t m_stamp;
    XFontOutlineGlyphMetrics m_metrics;
    int m_left;   /**< 位图左上角相对笔点 x 的偏移（像素）。 */
    int m_top;    /**< 位图左上角相对基线 y 的偏移（像素）。 */
    int m_width;
    int m_height;
    int m_originX; /**< 存入时的笔点绝对 x（x+translateX）。诊断/探针
                       记录字段（XGUI_ALPHA_INVARIANCE 比对同键异笔点
                       位图一致性；XGUI_ALPHA_KEY_POS=1 旧口径回滚时
                       重新参与键复核）。历史注：2026-10-09 页 0「与」
                       双实例（(310,213)/(84,317) 位图互异）与
                       2026-10-26 真机首帧残缺两案曾迫使笔点入键；
                       2026-10-31 探针实测当前代码同键异笔点 0 不一致
                       （cacheable 路径笔点恒整数 ⇒ 吸附链平移不变），
                       键默认剔除笔点（见 painterGlyphCacheHashOrigin 注）。 */
    int m_originY;
    uint8_t* m_alpha; /**< width*height 覆盖率，堆分配。 */
    bool m_valid;
} PainterGlyphAlphaCacheEntry;

static PainterGlyphAlphaCacheEntry
    g_glyphAlphaCache[XFONT_GLYPH_ALPHA_CACHE_ENTRIES];
static uint32_t g_glyphAlphaCacheStamp;

/* ========== 平移不变性取证探针（XGUI_ALPHA_INVARIANCE=1） ==========
 * 2026-10-09 页 0「与」毒化案复核：同 (face,cp,scaleKey) 在不同整数
 * 笔点光栅化的覆盖位图是否逐位一致（一致 ⇒ 位置可从缓存键剔除，
 * 缩放/平移期不再整段重光栅）。探针在 store 时线性扫同键异位条目
 * 比对（含尺寸），不改变任何行为；未设环境变量零开销。
 * 解析预判：整数笔点下 snap/配对/守卫全可写为 pen + f(设计坐标)
 * （roundf 对整数 pen 精确分配），位图应恒不变；若探针报错即为
 * 反例，须先修不变性再动键。 */
static int g_alphaInvMismatchCount;

static bool xpainter_alpha_invariance_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGUI_ALPHA_INVARIANCE");
        requested = value && value[0] == '1' && value[1] == '\0';
    }
    return requested;
}

static void painterGlyphAlphaCacheProbeInvariance(
    const XFontFace* face, uint32_t codepoint, uint32_t scaleKey,
    int originX, int originY, int width, int height, const uint8_t* alpha)
{
    int i;
    if (!xpainter_alpha_invariance_requested()) return;
    for (i = 0; i < XFONT_GLYPH_ALPHA_CACHE_ENTRIES; ++i)
    {
        const PainterGlyphAlphaCacheEntry* entry = &g_glyphAlphaCache[i];
        if (!entry->m_valid || entry->m_face != face ||
            entry->m_codepoint != codepoint ||
            entry->m_scaleKey != scaleKey)
            continue;
        if (entry->m_originX == originX && entry->m_originY == originY)
            continue; /* 同笔点复存：非不变性问题。 */
        if (entry->m_width != width || entry->m_height != height)
        {
            ++g_alphaInvMismatchCount;
            if (g_alphaInvMismatchCount <= 20)
                fprintf(stderr,
                        "ALPHA-INV-DIM cp=U+%04X scaleKey=%u "
                        "pen=(%d,%d) vs (%d,%d) dim=%dx%d vs %dx%d\n",
                        codepoint, scaleKey, originX, originY,
                        entry->m_originX, entry->m_originY,
                        width, height, entry->m_width, entry->m_height);
            continue;
        }
        if (alpha && entry->m_alpha &&
            XMemcmp(entry->m_alpha, alpha,
                    (size_t)width * (size_t)height) != 0)
        {
            ++g_alphaInvMismatchCount;
            if (g_alphaInvMismatchCount <= 20)
                fprintf(stderr,
                        "ALPHA-INV-MISMATCH cp=U+%04X scaleKey=%u "
                        "pen=(%d,%d) vs (%d,%d) dim=%dx%d\n",
                        codepoint, scaleKey, originX, originY,
                        entry->m_originX, entry->m_originY,
                        width, height);
        }
    }
}

/* 查找加速索引（对齐 Qt 字形缓存的哈希查找语义）：键哈希 → 槽位下标
   +1。索引陈旧无害——命中必须复核完整键，复核失败回退线性扫描并
   回填索引；存储/覆盖时同步写索引。 */
static uint16_t g_glyphAlphaIndex[1024];

static PainterGlyphAlphaCacheEntry* painterGlyphAlphaCacheFind(
    const XFontFace* face, uint32_t codepoint, uint32_t scaleKey,
    int originX, int originY)
{
    uint32_t bucket;
    int i;
    /* 键口径：默认位置无关（笔点参数仅作旧口径回滚与诊断记录用）；
       XGUI_ALPHA_KEY_POS=1 回退「笔点入键」。 */
    bool keyPos = xpainter_alpha_key_pos_requested();
    if (!face || scaleKey == 0u) return NULL;
    bucket = painterGlyphCacheHashOrigin(face, codepoint, scaleKey) &
             (uint32_t)(sizeof(g_glyphAlphaIndex) /
                        sizeof(g_glyphAlphaIndex[0]) - 1u);
    /* 快路径：索引指认的槽位键完全匹配（旧口径含笔点）。 */
    if (g_glyphAlphaIndex[bucket])
    {
        PainterGlyphAlphaCacheEntry* entry =
            &g_glyphAlphaCache[g_glyphAlphaIndex[bucket] - 1u];
        if (entry->m_valid && entry->m_face == face &&
            entry->m_codepoint == codepoint &&
            entry->m_scaleKey == scaleKey &&
            (!keyPos || (entry->m_originX == originX &&
                         entry->m_originY == originY)))
        {
            entry->m_stamp = ++g_glyphAlphaCacheStamp;
            return entry;
        }
    }
    for (i = 0; i < XFONT_GLYPH_ALPHA_CACHE_ENTRIES; ++i)
    {
        PainterGlyphAlphaCacheEntry* entry = &g_glyphAlphaCache[i];
        if (entry->m_valid && entry->m_face == face &&
            entry->m_codepoint == codepoint &&
            entry->m_scaleKey == scaleKey &&
            (!keyPos || (entry->m_originX == originX &&
                         entry->m_originY == originY)))
        {
            entry->m_stamp = ++g_glyphAlphaCacheStamp;
            g_glyphAlphaIndex[bucket] = (uint16_t)(i + 1);
            return entry;
        }
    }
    return NULL;
}

static PainterGlyphAlphaCacheEntry* painterGlyphAlphaCacheSlot(void)
{
    PainterGlyphAlphaCacheEntry* slot = NULL;
    uint32_t oldest = UINT_MAX;
    int i;
    for (i = 0; i < XFONT_GLYPH_ALPHA_CACHE_ENTRIES; ++i)
    {
        PainterGlyphAlphaCacheEntry* entry = &g_glyphAlphaCache[i];
        if (!entry->m_valid) return entry;
        if (entry->m_stamp < oldest)
        {
            oldest = entry->m_stamp;
            slot = entry;
        }
    }
    /* 淘汰最旧项：释放其位图并标记无效。 */
    if (slot && slot->m_alpha)
    {
        XFree_System(slot->m_alpha);
        slot->m_alpha = NULL;
    }
    if (slot) slot->m_valid = false;
    return slot;
}

static bool painterGlyphAlphaCacheStore(PainterGlyphAlphaCacheEntry* slot,
                                        const XFontFace* face,
                                        uint32_t codepoint, uint32_t scaleKey,
                                        const XFontOutlineGlyphMetrics*
                                            metrics,
                                        int originX, int originY,
                                        int left, int top, int width,
                                        int height, const uint8_t* alpha)
{
    uint8_t* copy;
    size_t bytes;
    if (!slot) return false;
    if (width <= 0 || height <= 0 ||
        (size_t)width * (size_t)height >
            (size_t)XFONT_GLYPH_ALPHA_CACHE_MAX_PIXELS)
        return false;
    bytes = (size_t)width * (size_t)height;
    copy = (uint8_t*)XMalloc_System(bytes);
    if (!copy) return false;
    XMemcpy(copy, alpha, bytes);
    painterGlyphAlphaCacheProbeInvariance(face, codepoint, scaleKey,
                                          originX, originY, width, height,
                                          alpha);
    if (slot->m_valid && slot->m_alpha)
    {
        XFree_System(slot->m_alpha);
        slot->m_alpha = NULL;
    }
    slot->m_face = face;
    slot->m_codepoint = codepoint;
    slot->m_scaleKey = scaleKey;
    slot->m_stamp = ++g_glyphAlphaCacheStamp;
    slot->m_metrics = *metrics;
    slot->m_originX = originX;
    slot->m_originY = originY;
    slot->m_left = left;
    slot->m_top = top;
    slot->m_width = width;
    slot->m_height = height;
    slot->m_alpha = copy;
    slot->m_valid = true;
    /* 同步写加速索引（哈希桶只记最近一次写入的槽位；被覆盖的旧
       索引项由命中时的键复核兜底）。哈希与查找同口径：默认位置
       无关，XGUI_ALPHA_KEY_POS=1 旧口径笔点入键（见键口径注）。 */
    g_glyphAlphaIndex[painterGlyphCacheHashOrigin(face, codepoint,
                                                  scaleKey) &
                      (uint32_t)(sizeof(g_glyphAlphaIndex) /
                                 sizeof(g_glyphAlphaIndex[0]) - 1u)] =
        (uint16_t)(slot - g_glyphAlphaCache + 1);
    return true;
}

#endif /* XFONT_GLYPH_ALPHA_CACHE_ON && ... && XFONT_OUTLINE_CACHE_ENTRIES > 0 */

/* ========== 文本覆盖率对比曲线（γ 校正 LUT，text-contrast-gamma） ========== */
/* 小字号中文灰度 AA 笔画半覆盖像素偏多、直写 255 少，视觉上笔画浓淡
   不均、整体发灰发虚。混合端按 γ 曲线加浓覆盖率后再合成：
   out = 255·(cov/255)^(10/XFONT_TEXT_CONTRAST_GAMMA_X10)，默认 32 即
   γ=3.2（γ2.6 档定量确证触达但 6x 仍几不可辨，暗段饱和故一步上调；
   内核 5 份 *_GLYPH_COVERAGE_GAMMA 独立副本须同步同值）；
   设 10 为 γ=1.0 恒等回退（逐位恢复原行为）。
   曲线只作用于混合端：灰度图缓存仍存原始 coverage，缓存键
   (face,cp,scaleKey|italic) 语义不变；0/255 两端恒等，覆盖 0 的跳过
   与 255 的直写快捷路径语义不变。LUT 惰性初始化一次（首帧文本绘制
   时构建 256 项，进程内不重建；subdiv 等编译期常量无跨版本污染）。 */
/**
 * @brief      灰度位图按覆盖率混合到当前绘制表面。
 * @details    与旧逐帧路径逐像素等价：coverage 0 跳过、255 直写 ink、
 *             中间值按覆盖率缩放 ink 的 alpha 后经 putPixel 走裁剪/
 *             合成/边界判定。唯一差异是 0 覆盖像素不再调用 putPixel。
 *             text-contrast-gamma：中间值先经覆盖率对比曲线 LUT
 *             （XFONT_TEXT_CONTRAST_GAMMA_X10，默认 γ=3.2，10=恒等）
 *             加浓再合成，直写与 fallback 两条路径同口径。
 */
static void painterGlyphAlphaBlend(XPainter* painter, const uint8_t* alpha,
                                   int left, int top, int width, int height,
                                   uint32_t ink)
{
    int i;
    int column;
    /* 覆盖率对比曲线 LUT（惰性初始化一次，取指针开销可忽略）：
       直写分支与 fallback 分支的 coverage 读取统一查表。
       分档键=本 painter 状态 DPR（painterTextBoostBand 注）。 */
    const uint8_t* contrastLut =
        painterTextContrastLut(painter->m_state.m_devicePixelRatio);
    /* 预乘 ARGB32 目标 + SourceOver + 无图案画刷时整块直写内存：
       预先求交裁剪盒得到有效区域，逐行按覆盖率混合（Qt raster 的
       blendColor with alpha map 同构）。逐像素 putPixel 每次重复做
       裁剪判定/合成/边界检查，文本密集页（表格/多行编辑/坐标轴刻度）
       是主要剩余成本。混合算式与 painterComposeColor 的 SourceOver
       分支逐位一致。 */
    if (XImage_format(painter->m_image) ==
            XImageFormat_ARGB32_Premultiplied &&
        painter->m_state.m_compositionMode ==
            XPainterCompositionMode_SourceOver &&
        !painterPatternActive(painter) &&
        XImage_isDetached(painter->m_image)
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
        /* 多矩形裁剪区域：整块直写只按包围盒 m_clipRect 求交，缝隙处
           过绘——退回 fallback 逐像素 putPixel（其内 XRegion_contains
           逐点判定），与 fillRect 快速路径 count<=1 门同构（对标 Qt
           raster 引擎 alpha-map blitter 对 clipRegion 的分段处理）。 */
        && (!painter->m_state.m_hasClip ||
            painter->m_state.m_clipRegion.count <= 1)
#endif /* XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON */
    )
    {
        /* 有效写入区 = 字形位图 ∩ painter 裁剪 ∪ 表面裁剪。 */
        int cl0 = 0;
        int ct0 = 0;
        int cr1 = XImage_width(painter->m_image);
        int cb1 = XImage_height(painter->m_image);
#if XPAINTER_CLIP_ON
        if (painter->m_state.m_hasClip)
        {
            if (painter->m_state.m_clipRect.x > cl0)
                cl0 = painter->m_state.m_clipRect.x;
            if (painter->m_state.m_clipRect.y > ct0)
                ct0 = painter->m_state.m_clipRect.y;
            if (painter->m_state.m_clipRect.x +
                    painter->m_state.m_clipRect.width < cr1)
                cr1 = painter->m_state.m_clipRect.x +
                      painter->m_state.m_clipRect.width;
            if (painter->m_state.m_clipRect.y +
                    painter->m_state.m_clipRect.height < cb1)
                cb1 = painter->m_state.m_clipRect.y +
                      painter->m_state.m_clipRect.height;
        }
#endif /* XPAINTER_CLIP_ON */
        if (g_surfaceClipActive &&
            painter->m_image == g_surfaceClipImage)
        {
            if (g_surfaceClipRect.x > cl0) cl0 = g_surfaceClipRect.x;
            if (g_surfaceClipRect.y > ct0) ct0 = g_surfaceClipRect.y;
            if (g_surfaceClipRect.x + g_surfaceClipRect.width < cr1)
                cr1 = g_surfaceClipRect.x + g_surfaceClipRect.width;
            if (g_surfaceClipRect.y + g_surfaceClipRect.height < cb1)
                cb1 = g_surfaceClipRect.y + g_surfaceClipRect.height;
        }
        {
            int y0 = top < ct0 ? ct0 : top;
            int y1 = top + height < cb1 ? top + height : cb1;
            uint8_t* base = XImage_bits(painter->m_image);
            int bpl = XImage_bytesPerLine(painter->m_image);
            unsigned sa = (ink >> 24) & 0xffu;
            unsigned sr = (ink >> 16) & 0xffu;
            unsigned sg = (ink >> 8) & 0xffu;
            unsigned sb = ink & 0xffu;
#define mul255v(a, b) ((unsigned)((a) * (b) + 127u) / 255u)
            if (!base || bpl <= 0) goto fallback;
            for (i = y0; i < y1; ++i)
            {
                const uint8_t* row = alpha + (size_t)(i - top) *
                                     (size_t)width;
                uint32_t* dst = (uint32_t*)(base + (size_t)i *
                                            (size_t)bpl);
                int x0 = left < cl0 ? cl0 : left;
                int x1 = left + width < cr1 ? left + width : cr1;
                int x;
                for (x = x0; x < x1; ++x)
                {
                    unsigned coverage = contrastLut[row[x - left]];
                    unsigned pa;
                    unsigned spR2;
                    unsigned spG2;
                    unsigned spB2;
                    unsigned ia;
                    unsigned dpR;
                    unsigned dpG;
                    unsigned dpB;
                    unsigned outA;
                    unsigned outPR;
                    unsigned outPG;
                    unsigned outPB;
                    uint32_t stored;
                    uint32_t da;
                    uint32_t dr;
                    uint32_t dg;
                    uint32_t db;
                    if (coverage == 0u) continue;
                    /* [perf 2026-10-15] 不透明目标快捷路径：da==255 时
                       反预乘恒等（dr=sRGB）、dpR=dr、outA=255、末端
                       反/再预乘均恒等——通式的 2~4 次硬件除法（÷da、
                       ÷outA）全部消去，每像素仅剩 6 次乘加；算式与
                       通式逐位等价（mul255v(x,255)=x、(x*255+127)/255
                       =x 的整数恒等式，见下注）。窗口 backing store
                       恒不透明，文本混合几乎全程走本分支。 */
                    stored = dst[x];
                    da = (stored >> 24u) & 0xffu;
                    if (da == 255u)
                    {
                        pa = mul255v(coverage, sa);
                        ia = 255u - pa;
                        dst[x] = 0xFF000000u |
                            ((mul255v(sr, pa) +
                              mul255v((stored >> 16u) & 0xffu, ia)) << 16u) |
                            ((mul255v(sg, pa) +
                              mul255v((stored >> 8u) & 0xffu, ia)) << 8u) |
                            (mul255v(sb, pa) +
                             mul255v(stored & 0xffu, ia));
                        continue;
                    }
                    /* 旧逐像素语义：像素颜色 = (ink.rgb 不变,
                       alpha = ink.alpha * cov / 255)，再按 SourceOver
                       合成（目标经 XImage_pixel 反预乘读入、结果反预乘
                       后重新预乘写回）。这里整行展开同算式。 */
                    pa = mul255v(coverage, sa);
                    spR2 = mul255v(sr, pa);
                    spG2 = mul255v(sg, pa);
                    spB2 = mul255v(sb, pa);
                    ia = 255u - pa;
                    if (da == 0u)
                    {
                        dr = dg = db = 0u;
                    }
                    else if (da == 255u)
                    {
                        dr = (stored >> 16u) & 0xffu;
                        dg = (stored >> 8u) & 0xffu;
                        db = stored & 0xffu;
                    }
                    else
                    {
                        dr = (((stored >> 16u) & 0xffu) * 255u + da / 2u) / da;
                        dg = (((stored >> 8u) & 0xffu) * 255u + da / 2u) / da;
                        db = ((stored & 0xffu) * 255u + da / 2u) / da;
                        if (dr > 255u) dr = 255u;
                        if (dg > 255u) dg = 255u;
                        if (db > 255u) db = 255u;
                    }
                    outA = pa + mul255v(da, ia);
                    dpR = mul255v(dr, da);
                    dpG = mul255v(dg, da);
                    dpB = mul255v(db, da);
                    outPR = spR2 + mul255v(dpR, ia);
                    outPG = spG2 + mul255v(dpG, ia);
                    outPB = spB2 + mul255v(dpB, ia);
                    if (outA == 0u)
                    {
                        dst[x] = 0u;
                        continue;
                    }
                    {
                        unsigned outR = (outPR * 255u + outA / 2u) / outA;
                        unsigned outG = (outPG * 255u + outA / 2u) / outA;
                        unsigned outB = (outPB * 255u + outA / 2u) / outA;
                        if (outR > 255u) outR = 255u;
                        if (outG > 255u) outG = 255u;
                        if (outB > 255u) outB = 255u;
                        dst[x] = (outA << 24u) |
                                 (((outR * outA + 127u) / 255u) << 16u) |
                                 (((outG * outA + 127u) / 255u) << 8u) |
                                 ((outB * outA + 127u) / 255u);
                    }
                }
            }
            return;
        }
    }
#if XPAINTER_ON
    /* 对标 Skia blitter 按目标格式分派 / LVGL blend_to_rgb565：非预乘
       目标若注册了行级字形 mask 内核，则整块按行 glyphMaskSpan 混合。
       门槛与上方直写版同构（SourceOver + 无图案画刷 + detached），但
       目标格式互斥——默认 ARGB32_Premultiplied 仍走上方直写版，既有
       路径字节级不变。裁剪求交逻辑保留（同上方直写版 painterGlyphAlphaBlend
       的包围盒求交区段），内层混合换成内核调用。 */
    if (XImage_format(painter->m_image) !=
            XImageFormat_ARGB32_Premultiplied &&
        painter->m_state.m_compositionMode ==
            XPainterCompositionMode_SourceOver &&
        !painterPatternActive(painter) &&
        XImage_isDetached(painter->m_image)
#if XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON
        /* 多矩形裁剪区域：同上方直写版的 count<=1 门——内核按行
           glyphMaskSpan 无法表达区域缝隙，退回逐像素兜底。 */
        && (!painter->m_state.m_hasClip ||
            painter->m_state.m_clipRegion.count <= 1)
#endif /* XPAINTER_CLIP_ON && XPAINTER_CLIP_REGION_ON */
    )
    {
        /* ops 取一次存局部，行循环内不再调 forFormat。 */
        const XRenderKernelOps* ops =
            XRenderKernel_forFormat(XImage_format(painter->m_image));
        if (ops && ops->glyphMaskSpan)
        {
            /* 有效写入区 = 字形位图 ∩ painter 裁剪 ∩ 表面裁剪。 */
            int cl0 = 0;
            int ct0 = 0;
            int cr1 = XImage_width(painter->m_image);
            int cb1 = XImage_height(painter->m_image);
            unsigned sa = (ink >> 24) & 0xffu;
            /* 内核约定颜色为预乘 ARGB32：按 ink 的 alpha 先行预乘，
               覆盖率调制由内核完成（直写版的两步乘法此处合为一步，
               数学等价、仅舍入次序不同）。 */
            uint32_t colorPrem = (sa << 24u) |
                ((((uint32_t)((ink >> 16u) & 0xffu) * sa + 127u) / 255u)
                 << 16u) |
                ((((uint32_t)((ink >> 8u) & 0xffu) * sa + 127u) / 255u)
                 << 8u) |
                (((uint32_t)(ink & 0xffu) * sa + 127u) / 255u);
#if XPAINTER_CLIP_ON
            if (painter->m_state.m_hasClip)
            {
                if (painter->m_state.m_clipRect.x > cl0)
                    cl0 = painter->m_state.m_clipRect.x;
                if (painter->m_state.m_clipRect.y > ct0)
                    ct0 = painter->m_state.m_clipRect.y;
                if (painter->m_state.m_clipRect.x +
                        painter->m_state.m_clipRect.width < cr1)
                    cr1 = painter->m_state.m_clipRect.x +
                          painter->m_state.m_clipRect.width;
                if (painter->m_state.m_clipRect.y +
                        painter->m_state.m_clipRect.height < cb1)
                    cb1 = painter->m_state.m_clipRect.y +
                          painter->m_state.m_clipRect.height;
            }
#endif /* XPAINTER_CLIP_ON */
            if (g_surfaceClipActive &&
                painter->m_image == g_surfaceClipImage)
            {
                if (g_surfaceClipRect.x > cl0) cl0 = g_surfaceClipRect.x;
                if (g_surfaceClipRect.y > ct0) ct0 = g_surfaceClipRect.y;
                if (g_surfaceClipRect.x + g_surfaceClipRect.width < cr1)
                    cr1 = g_surfaceClipRect.x + g_surfaceClipRect.width;
                if (g_surfaceClipRect.y + g_surfaceClipRect.height < cb1)
                    cb1 = g_surfaceClipRect.y + g_surfaceClipRect.height;
            }
            {
                int y0 = top < ct0 ? ct0 : top;
                int y1 = top + height < cb1 ? top + height : cb1;
                uint8_t* base = XImage_bits(painter->m_image);
                int bpl = XImage_bytesPerLine(painter->m_image);
                if (!base || bpl <= 0) goto fallback;
                for (i = y0; i < y1; ++i)
                {
                    const uint8_t* row = alpha + (size_t)(i - top) *
                                         (size_t)width;
                    int x0 = left < cl0 ? cl0 : left;
                    int x1 = left + width < cr1 ? left + width : cr1;
                    if (x1 > x0)
                        ops->glyphMaskSpan(base + (size_t)i * (size_t)bpl,
                                           x0, x1 - x0, row + (x0 - left),
                                           colorPrem);
                }
                return;
            }
        }
    }
#endif /* XPAINTER_ON */
#undef mul255v
fallback:
    for (i = 0; i < height; ++i)
    {
        const uint8_t* row = alpha + (size_t)i * (size_t)width;
        int py = top + i;
        for (column = 0; column < width; ++column)
        {
            unsigned coverage = contrastLut[row[column]];
            uint32_t pixel;
            if (coverage == 0u) continue;
            if (coverage >= 255u) pixel = ink;
            else
            {
                pixel = (ink & 0x00ffffffu) |
                        ((uint32_t)((coverage *
                            ((ink >> 24) & 0xffu) + 127u) / 255u)
                         << 24);
            }
            painterRaster_putPixel(painter, left + column, py, pixel);
        }
    }
}

/**
 * @brief      outline 字形的软件抗锯齿光栅（TextAntialiasing 驱动）。
 * @details    字形覆盖图统一经 `painterGlyphFtCoverage`（FreeType
 *             smooth 光栅化器，唯一字形光栅化器——原与 GPU 图集路径
 *             共用的自研面积子采样扫描线分支已随 XFONT_FT_RASTER 门
 *             移除；GPU 图集路径同一产出），配合混合端
 *             XFONT_TEXT_CONTRAST_GAMMA_X10 对比曲线加浓笔画）；
 *             每像素按覆盖率经 putPixel 混合（putPixel 内处理裁剪、
 *             合成模式与边界）。仅支持单位/纯平移变换（与 GPU 条件
 *             一致）；其它变换返回 false 由调用方回退既有 fillPath。
 *             单位/整数平移变换下光栅结果经灰度图缓存复用（位图以
 *             笔点为原点）；小数平移改变亚像素覆盖率，逐帧光栅。
 * @return     true 已绘制；false 不支持（调用方回退）。
 */
/* XFONT_TEXT_GRIDFIT v2：横画等宽保持对齐。v1 对每个非曲线端点独立
   取整，同一条细横画的上下两边可能各自圆整后拉宽（2px 虚胖）、塌到
   同一扫描线（笔画消失）或骑在两行之间（永久半覆盖灰带）。此处收集
   成品路径的近平横 LineTo 边、按 Y 排序、奇偶配对（扫描线奇偶性使
   嵌套带连续成对）；每对联合吸附，笔画保持 max(1, round(w)) 行整行
   实芯——不塌行、无灰带。其余非曲线点吸附到网格；曲线控制点保持
   亚像素。定长边表溢出时退化为逐点取整。 */
#define PAINTER_OUTLINE_HEDGE_MAX 96
typedef struct PainterOutlineHEdge
{
    int m_startIndex; /**< 承载线段起点的元素下标 */
    int m_endIndex;   /**< 承载线段终点的元素下标 */
    int m_ctrlIndex1; /**< 第一控制点元素下标，或 -1 */
    int m_ctrlIndex2; /**< 第二控制点元素下标，或 -1 */
    int m_contour;    /**< 轮廓 id（MoveTo 序号），供绕向判定 */
    float m_y;        /**< 边的原始中线 Y */
    float m_x0;       /**< 原始起点 X（重叠判定用） */
    float m_x1;       /**< 原始终点 X（重叠判定用） */
    float m_dx;       /**< 原始终点-起点 X 符号 */
} PainterOutlineHEdge;

#define PAINTER_OUTLINE_FLAT_TOL 2.0f
#define PAINTER_OUTLINE_CONTOUR_MAX 64

/* 返回 true 表示至少一个轮廓命中密度守卫（其几何把横画排得比吸附
   网格能承载的更密）；合成粗体膨胀用该返回值降档，防止密排叠带
   字形被焊死。 */
static bool painterOutlineGridFitStrokesY(XPainterPath* path)
{
    PainterOutlineHEdge edges[PAINTER_OUTLINE_HEDGE_MAX];
    int edgeCount = 0;
    int droppedEdges = 0;
    int i;
    int j;
    float prevX = 0.0f;
    float prevY = 0.0f;
    float areas[PAINTER_OUTLINE_CONTOUR_MAX];
    int contour = -1;
    bool denseHit = false;
    /* 密度守卫的"保持边"集合：触发对里相位相撞（独立取整必落同一
       半整线）的两条边保持设计 y。按边而非按轮廓保持——控 U+63A7 证
       明按轮廓投毒的爆炸半径不可接受：其扌部钩底/钩尾一对 dy=0.99
       的曲线边曾把整个轮廓（含 11px 外的正常 1.11px 横带）钉回设计
       几何，横带半覆盖发灰（16px 灰带缺陷残根）。 */
    uint8_t edgeHold[PAINTER_OUTLINE_HEDGE_MAX];
    if (!path || path->m_elementCount <= 0 || !path->m_elements) return false;
    for (i = 0; i < PAINTER_OUTLINE_CONTOUR_MAX; ++i) areas[i] = 0.0f;
    /* pass 1：收集近平横边（直线 + 被拉平的曲线——XFO 把平直笔画
       编码为 tame 三次曲线）；同时累加各轮廓的鞋带面积供绕向判定 */
    for (i = 0; i < path->m_elementCount; ++i)
    {
        XPainterPathElement* e = &path->m_elements[i];
        float ex;
        float ey;
        int isCurve = 0;
        if (e->m_type == XPainterPathElement_CurveToData) continue;
        if (e->m_type == XPainterPathElement_MoveTo)
        {
            ++contour;
            prevX = e->m_x1;
            prevY = e->m_y1;
            continue;
        }
        ex = e->m_x1;
        ey = e->m_y1;
        if (e->m_type == XPainterPathElement_CurveTo &&
            i + 2 < path->m_elementCount &&
            path->m_elements[i + 1].m_type ==
                XPainterPathElement_CurveToData &&
            path->m_elements[i + 2].m_type ==
                XPainterPathElement_CurveToData)
        {
            /* 鞋带项必须用线段真实终点：CurveTo 的 e->m_y1 是控制点 1，
               而 XFO 把平直笔画编码为 tame 曲线——累加控制点使曲线密集
               轮廓的绕向面积符号不稳（令 U+4EE4 翻转过），开/关角色
               互换导致栈配对整体休眠。 */
            ex = path->m_elements[i + 2].m_x1;
            ey = path->m_elements[i + 2].m_y1;
            isCurve = 1;
        }
        if (contour >= 0 && contour < PAINTER_OUTLINE_CONTOUR_MAX)
            areas[contour] += prevX * ey - ex * prevY;
        if (e->m_type == XPainterPathElement_LineTo)
        {
            if (XSystem_environment("XGUI_GRIDFIT_DEBUG") &&
                prevY > 200.0f && prevY < 260.0f &&
                prevX > 280.0f && prevX < 380.0f)
                fprintf(stderr, "GFDBG-LL dy=%.9f dx=%.4f y=%.6f x=%.4f\n",
                        ey - prevY, ex - prevX, (prevY + ey) * 0.5f, prevX);
            /* 近平横门槛 0.35→0.7（2026-10-10「确」口底横蒸发根修）：
               设计高 0.35~0.7px 的横带（口底横 dy≈0.7）此前被本门槛
               拒收、落 pass5 独立取整——两缘横跨取整边界时塌进同一行
               （零高蒸发、口不闭口，GRIDFIT=0 对照完整）。放宽后进
               pass3 整带配对，带高 round(0.7)=1 保持。浅斜边会被轻微
               拉平——笔画存活优先。 */
            if (fabsf(ey - prevY) <= 0.7f &&
                fabsf(ex - prevX) >= 0.5f)
            {
                if (edgeCount < PAINTER_OUTLINE_HEDGE_MAX)
                {
                    edges[edgeCount].m_startIndex = i - 1;
                    edges[edgeCount].m_endIndex = i;
                    edges[edgeCount].m_ctrlIndex1 = -1;
                    edges[edgeCount].m_ctrlIndex2 = -1;
                    edges[edgeCount].m_contour = contour;
                    edges[edgeCount].m_y = (prevY + ey) * 0.5f;
                    edges[edgeCount].m_x0 = prevX;
                    edges[edgeCount].m_x1 = ex;
                    edges[edgeCount].m_dx = ex - prevX;
                    ++edgeCount;
                }
                else
                {
                    ++droppedEdges;
                }
            }
        }
        else if (isCurve)
        {
            float midY = (prevY + ey) * 0.5f;
            if (XSystem_environment("XGUI_GRIDFIT_DEBUG") &&
                prevY > 200.0f && prevY < 260.0f &&
                prevX > 280.0f && prevX < 380.0f)
                fprintf(stderr,
                        "GFDBG-CV dy=%.9f dx=%.4f midY=%.6f x=%.4f "
                        "c1dy=%.4f c2dy=%.4f\n",
                        ey - prevY, ex - prevX, midY, prevX,
                        e->m_y1 - midY,
                        path->m_elements[i + 1].m_y1 - midY);
            if (fabsf(ey - prevY) <= 0.35f &&
                fabsf(e->m_y1 - midY) <= PAINTER_OUTLINE_FLAT_TOL &&
                fabsf(path->m_elements[i + 1].m_y1 - midY) <=
                    PAINTER_OUTLINE_FLAT_TOL &&
                fabsf(ex - prevX) >= 0.5f)
            {
                if (edgeCount < PAINTER_OUTLINE_HEDGE_MAX)
                {
                    edges[edgeCount].m_startIndex = i - 1;
                    edges[edgeCount].m_endIndex = i + 2;
                    edges[edgeCount].m_ctrlIndex1 = i;
                    edges[edgeCount].m_ctrlIndex2 = i + 1;
                    edges[edgeCount].m_contour = contour;
                    edges[edgeCount].m_y = midY;
                    edges[edgeCount].m_x0 = prevX;
                    edges[edgeCount].m_x1 = ex;
                    edges[edgeCount].m_dx = ex - prevX;
                    ++edgeCount;
                }
                else
                {
                    ++droppedEdges;
                }
            }
        }
        prevX = ex;
        prevY = ey;
        if (isCurve) i += 2;
    }
    /* pass 2：构建扫描事件。带顶（墨在下）= 开带，带底（墨在上）=
       关带；边的墨侧由所在轮廓的绕向决定。 */
    int evEdge[PAINTER_OUTLINE_HEDGE_MAX];
    float evY[PAINTER_OUTLINE_HEDGE_MAX];
    int evClose[PAINTER_OUTLINE_HEDGE_MAX];
    int evCount = 0;
    for (i = 0; i < edgeCount; ++i)
    {
        int c = edges[i].m_contour;
        float w = 0.0f;
        bool inkBelow;
        if (c >= 0 && c < PAINTER_OUTLINE_CONTOUR_MAX) w = areas[c];
        inkBelow = (w > 0.0f) == (edges[i].m_dx > 0.0f);
        if (evCount >= PAINTER_OUTLINE_HEDGE_MAX)
        {
            ++droppedEdges;
            continue;
        }
        evEdge[evCount] = i;
        evY[evCount] = edges[i].m_y;
        evClose[evCount] = inkBelow ? 0 : 1; /* 0 = 开带，1 = 关带 */
        ++evCount;
    }
    /* 按（Y，关带先于开带）排序事件 */
    for (i = 1; i < evCount; ++i)
    {
        int te = evEdge[i];
        float ty = evY[i];
        int tc = evClose[i];
        j = i - 1;
        while (j >= 0 && (evY[j] > ty ||
                          (evY[j] == ty && evClose[j] < tc)))
        {
            evEdge[j + 1] = evEdge[j];
            evY[j + 1] = evY[j];
            evClose[j + 1] = evClose[j];
            --j;
        }
        evEdge[j + 1] = te;
        evY[j + 1] = ty;
        evClose[j + 1] = tc;
    }
    /* 密度守卫（跨轮廓）：横画排得比 ~1px 更密（矗式叠带：0.5px 带 +
       0.5px 间隙）的轮廓无法在 1px 网格上吸附而不焊接——任何逐带策略
       都装不下 1px 周期里的 2px 周期。不可吸附的边对按边保持设计 y
       （见下方窗口扫描），其亚像素周期交由 8x8 面积采样输出设计灰
       阶；同轮廓其余横带照常吸附。 */
    int stack[PAINTER_OUTLINE_HEDGE_MAX];
    int stackTop = 0;
    int contourSkip[PAINTER_OUTLINE_CONTOUR_MAX];
    /* 每轮廓记录上一条已吸附带的带底，做间隙保护：密排字的横带相距
       ~1px，各带中线独立取整时会互相蠕变靠拢 */
    float lastBottom[PAINTER_OUTLINE_CONTOUR_MAX];
    for (i = 0; i < PAINTER_OUTLINE_CONTOUR_MAX; ++i)
    {
        contourSkip[i] = 0;
        lastBottom[i] = -1e9f;
    }
    for (i = 0; i < PAINTER_OUTLINE_HEDGE_MAX; ++i) edgeHold[i] = 0;
    /* 跨轮廓密度守卫（窗口扫描 + 相位判 + 按边保持）：事件已按 Y 升
       序，对每个事件向 Y+ 方向扫 <1.0px 内的全部事件对。判距阈值取
       1.0px 而非更大：pass5 独立取整下相距 >=1.0px 的两条边必各归半
       整线、无相位可塌；阈值过大（旧 1.3px）会把 16px 字 1.05~1.39px
       的正常单带开/合边全部误毒成灰带（础 U+7840 类横带发灰根因）。
       只查相邻会被等 y 段插队骗过——演(U+6F14) 镜像孔洞左格底边与
       右格顶边 dy=0.88 却隔有同 y 段，漏判则左半横带塌 0 厚。x 范围
       必须先归一化方向：同一带开/合边绕向必相反，直接用原始
       m_x0/m_x1 求 overlap 恒负、守卫永不触发；归一化后 x 重叠
       <=0.5px 的两边互不相触、可独立吸附，不得互毒（础=石+出两部横
       带 y 近而 x 离）。
       对触发对的处置（相位判，替代旧整轮廓投毒）：pass5 把每条边独
       立取整到最近半整线，两边落点不同半整线时天然分离 >=1px，焊接
       /塌并无从发生——旧版此时把两侧整轮廓钉回设计几何，是把"个别
       边对不可吸附"扩大成"整轮廓不可吸附"，殃及同轮廓远处正常横带
       （控 U+63A7 扌部 1.11px 横带被 11px 外钩底/钩尾对毒成灰带）。
       仅当两边取整落点撞在同一半整线（真可塌）才保持这两条边的设
       计 y（pass3 不配对、pass5 不取整），局部等价旧投毒而不再扩散；
       保持边所在的薄带/窄隙按设计亚像素输出灰阶（1px 网格装不下
       <1px 周期，矗 U+77D7 式叠带语义不变）。整轮廓跳过仅保留为
       pass5 保持集合分配失败的回退路径（宁灰勿焊）。 */
    for (i = 0; i < evCount; ++i)
    {
        float x0A = edges[evEdge[i]].m_x0;
        float x1A = edges[evEdge[i]].m_x1;
        float loA = x0A < x1A ? x0A : x1A;
        float hiA = x0A < x1A ? x1A : x0A;
        int cA = edges[evEdge[i]].m_contour;
        if (!(cA >= 0 && cA < PAINTER_OUTLINE_CONTOUR_MAX)) continue;
        for (j = i + 1; j < evCount && evY[j] - evY[i] < 1.0f; ++j)
        {
            float x0B = edges[evEdge[j]].m_x0;
            float x1B = edges[evEdge[j]].m_x1;
            float loB = x0B < x1B ? x0B : x1B;
            float hiB = x0B < x1B ? x1B : x0B;
            float overlap = (hiA < hiB ? hiA : hiB) -
                            (loA > loB ? loA : loB);
            if (overlap <= 0.5f) continue;
            if (roundf(evY[i] - 0.5f) != roundf(evY[j] - 0.5f)) continue;
            edgeHold[evEdge[i]] = 1;
            edgeHold[evEdge[j]] = 1;
            denseHit = true;
        }
    }
    /* pass 3：栈扫描——每次关带弹出最近开放的带顶（LIFO = 最近带，
       任意嵌套都正确），配对因此不可能跨带。每对把两端（端点与控制
       点）按同一 delta 平移，保持微拱笔形的同时落到 max(1, round(w))
       行整行实芯。像素行 n 覆盖 [n-0.5, n+0.5)，带边缘落在半整数。 */
    for (i = 0; i < evCount; ++i)
    {
        int cT;
        if (contourSkip[edges[evEdge[i]].m_contour]) continue;
        if (edgeHold[evEdge[i]]) continue; /* 保持边：不进栈、不被配对位移 */
        cT = edges[evEdge[i]].m_contour;
        (void)cT;
            if (evClose[i] == 0)
            {
                if (stackTop < PAINTER_OUTLINE_HEDGE_MAX)
                    stack[stackTop++] = evEdge[i];
                continue;
            }
            if (stackTop > 0)
            {
                int t = stack[--stackTop];
                int b = evEdge[i];
                int c = edges[t].m_contour;
                float prevBottom = (c >= 0 && c < PAINTER_OUTLINE_CONTOUR_MAX)
                                       ? lastBottom[c]
                                       : -1e9f;
                float overlap =
                    (edges[t].m_x1 < edges[b].m_x1 ? edges[t].m_x1
                                                   : edges[b].m_x1) -
                    (edges[t].m_x0 > edges[b].m_x0 ? edges[t].m_x0
                                                   : edges[b].m_x0);
                float width;
                float mid;
                float loSnapped;
                float delta;
                /* 跨轮廓守卫。横画的两条边必属同一闭合轮廓；LIFO 栈会
                   交错轮廓（山 0x5C71：底横的顶边弹出了邻轮廓的竖笔底
                   边，宽度被撑到 2px 并焊死上方间隙）。弹出的边来自另
                   一轮廓即丢弃该配对：两边落入 pass5 逐点取整。 */
                if (c != edges[b].m_contour) continue;
                /* V/U 形笔画部件在两个轮廓间共享顶点 y：绕向把一侧判为
                   带顶、另一侧判为带底且高度几乎相同，LIFO 弹栈会把它们
                   配成"带"——实际是同一条斜笔自折叠（令的下半）。真横带
                   的两条边 x 有重叠；顶点对没有。拒绝顶点对——两边落入
                   pass5 逐点取整（斜笔本就无需压平/拉宽）。 */
                if (overlap <= 0.5f) continue;
                /* 上述 skip 检查基于排序相邻性；密集轮廓被整体跳过，幸存
                   的配对必属稀疏轮廓 */
                if (c >= 0 && c < PAINTER_OUTLINE_CONTOUR_MAX &&
                    contourSkip[c])
                    continue;
                width = roundf(edges[b].m_y - edges[t].m_y);
                mid = (edges[t].m_y + edges[b].m_y) * 0.5f;
                if (width < 1.0f) width = 1.0f;
                loSnapped = roundf(mid - width * 0.5f) - 0.5f;
                /* 同轮廓上一条带的间隙保护：[loSnapped, loSnapped+width]
                   不得侵入 (prevBottom, prevBottom + 1)——开放间隙须保持
                   ≥ 1px，会侵入则向下偏移。 */
                if (loSnapped < prevBottom + 1.0f &&
                    loSnapped > prevBottom - 0.5f)
                    loSnapped = prevBottom + 1.0f;
                delta = (loSnapped + width * 0.5f) - mid;
                /* 平移上限守卫（2026-10-10「确」口底横蒸发根修）：同轮
                   廓 LIFO 配对会把「口底横」这类与相邻笔画缘线序交错的
                   短横配到错误的带上，delta 把整条带搬离原位 >1px。
                   合法横带的 mid 本就贴近半整线、|delta| <= ~0.6（峨/帢
                   实测 0.53/0.57）；超限即判错误配对，两边落 pass5 逐
                   点取整（宁灰勿焊同政策）。 */
                if (delta > 0.6f || delta < -0.6f)
                {
                    continue;
                }
                if (c >= 0 && c < PAINTER_OUTLINE_CONTOUR_MAX)
                    lastBottom[c] = loSnapped + width;
                path->m_elements[edges[t].m_startIndex].m_y1 += delta;
                path->m_elements[edges[t].m_endIndex].m_y1 += delta;
                path->m_elements[edges[b].m_startIndex].m_y1 += delta;
                path->m_elements[edges[b].m_endIndex].m_y1 += delta;
                if (edges[t].m_ctrlIndex1 >= 0)
                    path->m_elements[edges[t].m_ctrlIndex1].m_y1 += delta;
                if (edges[t].m_ctrlIndex2 >= 0)
                    path->m_elements[edges[t].m_ctrlIndex2].m_y1 += delta;
                if (edges[b].m_ctrlIndex1 >= 0)
                    path->m_elements[edges[b].m_ctrlIndex1].m_y1 += delta;
                if (edges[b].m_ctrlIndex2 >= 0)
                    path->m_elements[edges[b].m_ctrlIndex2].m_y1 += delta;
            }
            /* 空栈时的关带事件落入 pass5 逐点取整 */
        }
    /* pass 4：近平竖直平坦曲线拍直到一条整列，竖笔边缘不再拖半像素灰尾 */
    {
        int elementContour = -1;
        for (i = 1; i < path->m_elementCount; ++i)
        {
            XPainterPathElement* e = &path->m_elements[i];
            if (e->m_type == XPainterPathElement_MoveTo) ++elementContour;
            if (e->m_type == XPainterPathElement_CurveTo &&
                i + 2 < path->m_elementCount &&
                path->m_elements[i + 1].m_type ==
                    XPainterPathElement_CurveToData &&
                path->m_elements[i + 2].m_type ==
                    XPainterPathElement_CurveToData)
            {
                XPainterPathElement* prev = &path->m_elements[i - 1];
                XPainterPathElement* end = &path->m_elements[i + 2];
                float midX = (prev->m_x1 + end->m_x1) * 0.5f;
                if (fabsf(end->m_x1 - prev->m_x1) <= 0.35f &&
                    fabsf(e->m_x1 - midX) <= PAINTER_OUTLINE_FLAT_TOL &&
                    fabsf(path->m_elements[i + 1].m_x1 - midX) <=
                        PAINTER_OUTLINE_FLAT_TOL &&
                    fabsf(end->m_y1 - prev->m_y1) >= 0.5f)
                {
                    float col = roundf(midX - 0.5f) + 0.5f;
                    if (elementContour >= 0 &&
                        elementContour < PAINTER_OUTLINE_CONTOUR_MAX)
                    {
                        /* 墨侧守卫（2026-10-05 巡检服 U+670D/滩 U+6EE9 削
                           笔根修）：端点已被 sink 吸附在半整列上，
                           midX=col，位移全在控制点——把鼓向墨侧（笔画
                           内）的控制点拉平到列线 = 削掉该段笔画设计宽
                           度（服的月部内竖近黑 ink100 -11、巡检判据 D
                           元凶）；拉离墨侧 = 增宽消灰尾（pass4 本意，
                           放行）。绕向+行进方向定墨侧（与 pass2 同口
                           径：w>0 轮廓下行竖边墨在左），任一控制点内移
                           超容差即放弃本边整列吸附，保留设计亚像素 x
                           （γ 曲线把残余半覆盖提浓）。 */
                        float dy = end->m_y1 - prev->m_y1;
                        bool inkLeft = (areas[elementContour] > 0.0f) ==
                                       (dy > 0.0f);
                        float d1 = col - e->m_x1;
                        float d2 = col - path->m_elements[i + 1].m_x1;
                        bool narrow1 = inkLeft ? (d1 < -0.05f) : (d1 > 0.05f);
                        bool narrow2 = inkLeft ? (d2 < -0.05f) : (d2 > 0.05f);
                        if (narrow1 || narrow2)
                            continue; /* 内移削笔：保留设计控制点，不吸此列 */
                    }
                    prev->m_x1 = col;
                    end->m_x1 = col;
                    e->m_x1 = col;
                    path->m_elements[i + 1].m_x1 = col;
                }
            }
        }
    }
    /* pass 5：其余非曲线点吸附到半整数跨度网格（像素行 n 覆盖
       [n-0.5, n+0.5)）；已配对带本就在该网格上，重复取整为恒等。
       密度守卫的保持边（含其端点与控制点）不取整：其设计几何把
       <1px 的笔画/间隙排进 1px 网格装不下的亚像素周期，独立取整会
       把相位相撞的两边塌到同一行（矗 U+77D7 焊接）。面积采样按设
       计输出灰阶替代。保持集合按边精确圈定——共享端点的邻边不在
       保持集合内时其端点仍取整（该点吸附是既有语义），保持边因此
       至多轻微倾斜、不会整带消失。 */
    {
        int elementContour = -1;
        uint8_t* elemHold = (uint8_t*)XMalloc_System(
            (size_t)path->m_elementCount);
        if (!elemHold)
        {
            /* 分配失败回退旧整轮廓语义：保持边所在轮廓整体保持设计
               y（宁灰勿焊——守卫结论不能因 OOM 反转成焊接）。 */
            for (i = 0; i < edgeCount; ++i)
                if (edgeHold[i] &&
                    edges[i].m_contour >= 0 &&
                    edges[i].m_contour < PAINTER_OUTLINE_CONTOUR_MAX)
                    contourSkip[edges[i].m_contour] = 1;
        }
        else
        {
            XMemset(elemHold, 0, (size_t)path->m_elementCount);
            for (i = 0; i < edgeCount; ++i)
            {
                int k;
                if (!edgeHold[i]) continue;
                for (k = edges[i].m_startIndex; k <= edges[i].m_endIndex;
                     ++k)
                    elemHold[k] = 1;
            }
        }
        /* 短横带塌缩守卫（锚点域版，2026-10-10「确」口底横蒸发根修）：
           设计高 0.35~1.0px 的横带两缘若为曲线端点（hinting 把平直横
           编成 tame 曲线），相邻 LineTo 判据抓不到（「确」口底横左半
           C→C 端点对 354.06/354.62 → pass5 独立取整同塌 354.5、零高
           蒸发）。预扫锚点序列（MoveTo/LineTo/CurveTo 端点），相邻锚
           点 round 后同 y 且设计 |dy|∈(0.05,1.0) → 按设计上下序错开
           ±0.5。 */
        {
            float *snapY2 = (float *)XMalloc_System(
                (size_t)path->m_elementCount * sizeof(float));
            float ax2[1024];
            float ay2[1024];
            int ai2[1024];
            int aC2[1024];
            int an2 = 0;
            int cc2 = -1;
            if (snapY2)
            {
                for (i = 0; i < path->m_elementCount; ++i)
                {
                    XPainterPathElement* e = &path->m_elements[i];
                    snapY2[i] = roundf(e->m_y1 - 0.5f) + 0.5f;
                }
                for (i = 0; i < path->m_elementCount && an2 < 1024; ++i)
                {
                    XPainterPathElement* e = &path->m_elements[i];
                    if (e->m_type == XPainterPathElement_MoveTo) ++cc2;
                    if (e->m_type == XPainterPathElement_CurveToData)
                    {
                        if (i + 1 >= path->m_elementCount ||
                            path->m_elements[i + 1].m_type !=
                                XPainterPathElement_CurveToData)
                        {
                            ax2[an2] = e->m_x1; ay2[an2] = e->m_y1;
                            ai2[an2] = i; aC2[an2] = cc2; ++an2;
                        }
                        continue;
                    }
                    if (e->m_type == XPainterPathElement_CurveTo) continue;
                    ax2[an2] = e->m_x1; ay2[an2] = e->m_y1;
                    ai2[an2] = i; aC2[an2] = cc2; ++an2;
                }
                for (i = 1; i < an2; ++i)
                {
                    float dy = ay2[i] - ay2[i - 1];
                    int iA = ai2[i - 1];
                    int iB = ai2[i];
                    if (aC2[i] != aC2[i - 1]) continue;
                    if (snapY2[i] != snapY2[i - 1]) continue;
                    if (dy > -1.0f && dy < 1.0f &&
                        (dy > 0.05f || dy < -0.05f))
                    {
                        if (dy > 0.0f)
                        {
                            snapY2[iA] = snapY2[iA] - 0.5f;
                            snapY2[iB] = snapY2[iB] + 0.5f;
                        }
                        else
                        {
                            snapY2[iB] = snapY2[iB] - 0.5f;
                            snapY2[iA] = snapY2[iA] + 0.5f;
                        }
                    }
                }
            }
            for (i = 0; i < path->m_elementCount; ++i)
            {
                XPainterPathElement* e = &path->m_elements[i];
                if (e->m_type == XPainterPathElement_MoveTo) ++elementContour;
                if (e->m_type == XPainterPathElement_CurveToData) continue;
                if (elementContour >= 0 &&
                    elementContour < PAINTER_OUTLINE_CONTOUR_MAX &&
                    contourSkip[elementContour])
                    continue;
                if (elemHold && elemHold[i]) continue;
                e->m_y1 = snapY2 ? snapY2[i]
                                : (roundf(e->m_y1 - 0.5f) + 0.5f);
            }
            if (snapY2) XFree_System(snapY2);
        }
        /* 短横带塌缩守卫（2026-10-10「确」口底横蒸发根修）：设计高
           0.35~1.0px 的横带两条缘不满足 pass3 的 |dy|<=0.35 近平横
           门槛、落入本遍独立取整——roundf(y-0.5)+0.5 会把横跨取整边
           界的两缘塌进同一行（口底横两缘 353.2/353.9 → 同塌 353.5，
           零高蒸发，GRIDFIT=0 对照完整）。预扫路径序相邻端点对：取整
           后等 y 且设计非零高（|dy|>0.05）的直线段两端，按设计上下
           序强制错开成相邻两行（上缘 -0.5、下缘 +0.5），保持 >=1px
           带高；其余端点照旧独立取整。与 pass3 的分工：pass3 管
           近平横（dy<=0.35）的整带吸附，本守卫管 0.35~1.0px 中高带
           的塌缩。 */
        {
            float *snapY = (float *)XMalloc_System(
                (size_t)path->m_elementCount * sizeof(float));
            if (snapY)
            {
                for (i = 0; i < path->m_elementCount; ++i)
                {
                    XPainterPathElement* e = &path->m_elements[i];
                    snapY[i] = roundf(e->m_y1 - 0.5f) + 0.5f;
                }
                for (i = 1; i < path->m_elementCount; ++i)
                {
                    XPainterPathElement* pe = &path->m_elements[i - 1];
                    XPainterPathElement* e = &path->m_elements[i];
                    if (e->m_type == XPainterPathElement_CurveToData ||
                        pe->m_type == XPainterPathElement_CurveToData)
                        continue;
                    if (pe->m_type != XPainterPathElement_LineTo &&
                        e->m_type != XPainterPathElement_LineTo)
                        continue;
                    float a = pe->m_y1;
                    float b = e->m_y1;
                    float ra = snapY[i - 1];
                    float rb = snapY[i];
                    float dy = b - a;
                    if (ra == rb && (dy > 0.05f || dy < -0.05f) &&
                        dy > -1.0f && dy < 1.0f)
                    {
                        if (dy > 0.0f)
                        {
                            snapY[i - 1] = ra - 0.5f;
                            snapY[i] = rb + 0.5f;
                        }
                        else
                        {
                            snapY[i] = rb - 0.5f;
                            snapY[i - 1] = ra + 0.5f;
                        }
                    }
                }
            }
            for (i = 0; i < path->m_elementCount; ++i)
            {
                XPainterPathElement* e = &path->m_elements[i];
                if (e->m_type == XPainterPathElement_MoveTo) ++elementContour;
                if (e->m_type == XPainterPathElement_CurveToData) continue;
                if (elementContour >= 0 &&
                    elementContour < PAINTER_OUTLINE_CONTOUR_MAX &&
                    contourSkip[elementContour])
                    continue;
                if (elemHold && elemHold[i]) continue;
                e->m_y1 = snapY ? snapY[i]
                                : (roundf(e->m_y1 - 0.5f) + 0.5f);
            }
            if (snapY) XFree_System(snapY);
        }
        if (elemHold) XFree_System(elemHold);
    }
    /* pass 5.5：同列邻盒共享边对齐（2026-10-10「确」口竖断裂根修，
       服务模式 700 几何 fbsnap 实证）。autohint 关闭后的原生 hinting
       轮廓把「确」的口拆成 4 个独立闭合小盒（左右壁各一盒、上下部
       各一盒），pass5 独立取整后相邻两盒的共享边错位（上盒底
       347.5 / 下盒顶 348.0），0.47px 真缝 + 0.5px 边线错位在面板上
       呈现为竖笔断 1-2 行（口不闭口）。修复：pass5 后扫描各轮廓的
       包围盒，若两轮廓垂直相邻（缝 <1.2px）且左壁（或右壁）x 对齐
       （差 <0.6px），把下轮廓整体平移使其顶边贴齐上轮廓底边——共
       享边重合后竖笔连续。仅平移整轮廓（不改带宽），底横带随动但
       保持 1px 高。 */
    {
        float bxMin[PAINTER_OUTLINE_CONTOUR_MAX];
        float bxMax[PAINTER_OUTLINE_CONTOUR_MAX];
        float byMin[PAINTER_OUTLINE_CONTOUR_MAX];
        float byMax[PAINTER_OUTLINE_CONTOUR_MAX];
        int bxValid[PAINTER_OUTLINE_CONTOUR_MAX];
        int ci2 = -1;
        int a;
        int i2;
        for (i = 0; i < PAINTER_OUTLINE_CONTOUR_MAX; ++i)
            bxValid[i] = 0;
        for (i = 0; i < path->m_elementCount; ++i)
        {
            XPainterPathElement* e = &path->m_elements[i];
            if (e->m_type == XPainterPathElement_MoveTo) ++ci2;
            if (ci2 < 0 || ci2 >= PAINTER_OUTLINE_CONTOUR_MAX) continue;
            if (e->m_type == XPainterPathElement_CurveToData) continue;
            if (!bxValid[ci2])
            {
                bxMin[ci2] = bxMax[ci2] = e->m_x1;
                byMin[ci2] = byMax[ci2] = e->m_y1;
                bxValid[ci2] = 1;
            }
            else
            {
                if (e->m_x1 < bxMin[ci2]) bxMin[ci2] = e->m_x1;
                if (e->m_x1 > bxMax[ci2]) bxMax[ci2] = e->m_x1;
                if (e->m_y1 < byMin[ci2]) byMin[ci2] = e->m_y1;
                if (e->m_y1 > byMax[ci2]) byMax[ci2] = e->m_y1;
            }
        }
        for (a = 0; a < PAINTER_OUTLINE_CONTOUR_MAX; ++a)
        {
            if (!bxValid[a]) continue;
            for (i2 = a + 1; i2 < PAINTER_OUTLINE_CONTOUR_MAX; ++i2)
            {
                float shift;
                if (!bxValid[i2]) continue;
                /* 垂直相邻：下盒顶 - 上盒底 ∈ (0, 1.2px) */
                if (byMin[i2] - byMax[a] <= 0.01f ||
                    byMin[i2] - byMax[a] >= 1.2f)
                    continue;
                /* 左壁对齐或右壁对齐（差 <0.6px） */
                if (fabsf(bxMin[i2] - bxMin[a]) >= 0.6f &&
                    fabsf(bxMax[i2] - bxMax[a]) >= 0.6f)
                    continue; /* 左右壁都不对齐：非同列邻盒 */
                shift = byMax[a] - byMin[i2]; /* 上移至贴齐 */
                if (shift <= 0.01f || shift >= 1.2f) continue;
                /* 平移下轮廓所有端点 */
                {
                    int cc = -1;
                    for (i = 0; i < path->m_elementCount; ++i)
                    {
                        XPainterPathElement* e = &path->m_elements[i];
                        if (e->m_type == XPainterPathElement_MoveTo) ++cc;
                        if (cc != i2) continue;
                        if (e->m_type == XPainterPathElement_CurveToData)
                            continue;
                        e->m_y1 -= shift;
                    }
                }
                byMax[i2] -= shift;
                byMin[i2] -= shift;
            }
        }
    }
    /* pass 6：塌缩竖笔修复（设计忠实，2026-10-05 全字库巡检峨 U+5CE8/
       帢 U+5E62/幭 U+5E3C 整笔消失根修）。sink 逐点 X 取整会把宽 <1px
       的竖笔两条边吸进同一列（峨的山部竖笔设计 [9.09,9.97] → 零宽墙
       [9.5,9.5]，ink200 -35%、整笔消失）——逐边独立取整无法感知对侧
       边，属结构性盲区。
       检测：sink 已把每个端点的设计 x stash 在元素空闲字段 m_x2（控
       制点无 stash、m_x2=0）。同一「轮廓连续、吸附列相同」的 run 内
       若出现 ≥2 个互异（0.3px 链式聚类）设计 x，即证明多条设计边被
       塌进同一列。
       修复：按设计序贪心分配互异的相邻半整列边（最近优先、单调不交
       叉——保持设计左右序与笔画间隙），各点随其设计簇的边移动；无
       stash 的控制点随最近的边同行。1 簇（健康单墙/微斜边）零改动；
       簇/点数超容量的复杂字形保守跳过。 */
    {
        float px[1024], py[1024], pd[1024];
        int pContour[1024];
        int pIdx[1024];
        int ptCount = 0;
        int ci = -1;
        int gStart;
        int gEnd;
        int g;
        int i2;
        int a;
        for (i = 0; i < path->m_elementCount && ptCount < 1024; ++i)
        {
            XPainterPathElement* e = &path->m_elements[i];
            if (e->m_type == XPainterPathElement_MoveTo) ++ci;
            px[ptCount] = e->m_x1;
            py[ptCount] = e->m_y1;
            pd[ptCount] = e->m_x2;
            pContour[ptCount] = ci;
            pIdx[ptCount] = i;
            ++ptCount;
        }
        for (gStart = 0; gStart < ptCount; gStart = gEnd)
        {
            float designs[8];
            float centers[8];
            float edges[8];
            float spanLo[8];
            float spanHi[8];
            float prevEdge = -1.0e9f;
            float colX;
            int clusterCount = 0;
            int broken = 0;
            float yLo;
            float yHi;
            gEnd = gStart + 1;
            yLo = py[gStart];
            yHi = py[gStart];
            colX = px[gStart];
            /* 链判只看端点（有 stash，pd!=0）的吸附列：单条 tame 曲线
               边的两端点可同落一列而其控制点保持设计分数 x（pass4 未
               拍平或墨侧守卫拒拍平），逐点等 x 链会在控制点处断链，
               塌进同列的吞笔竖边成不了 run（T/儿@8、|/\@10、W@14、
               剐/氒@12 类根因）。控制点（pd==0）不参与链判、随组携
               带——组首必为端点（断链只发生在端点异列或换轮廓处），
               colX 以其为列基准。 */
            while (gEnd < ptCount &&
                   pContour[gEnd] == pContour[gEnd - 1])
            {
                if (pd[gEnd] != 0.0f && px[gEnd] != colX) break;
                if (py[gEnd] < yLo) yLo = py[gEnd];
                if (py[gEnd] > yHi) yHi = py[gEnd];
                ++gEnd;
            }
            if (yHi - yLo < 1.0f) continue; /* 点缀性短段：无吞笔可言 */
            /* 有 stash 的端点设计 x：0.3px 链式聚类（先升序再合并）。 */
            for (g = gStart; g < gEnd; ++g)
            {
                if (pd[g] == 0.0f) continue;
                if (clusterCount >= 8)
                {
                    broken = 1; /* 设计边超 8：整组保守放弃 */
                    break;
                }
                designs[clusterCount] = pd[g];
                ++clusterCount;
            }
            if (broken || clusterCount <= 1) continue;
            for (a = 1; a < clusterCount; ++a)
            {
                float dv = designs[a];
                int a3 = a - 1;
                while (a3 >= 0 && designs[a3] > dv)
                {
                    designs[a3 + 1] = designs[a3];
                    --a3;
                }
                designs[a3 + 1] = dv;
            }
            /* 聚类真去重（2026-10-08「即」右卩墙修复）：同缘多端点的
               stash 值重复（两缘各 2 端点 {13.016,13.016,13.891,13.891}），
               旧 centers 写法每点占一槽、重复值合并填同值——重复 center
               槽成空巢（归簇 argmin 并列全落低 index），span 判据遇空巢
               (hi-lo = -2e9) 必 broken，整组保守跳过 = 零宽墙永不修复
               （峨/帢/幭当年每缘单端点无重复值，未触发）。改为真聚类：
               只有偏离前一 center >0.3px 才新增簇，clusterCount 收缩到
               互异簇数；designs[] 仍全量，归簇 argmin 不受影响。 */
            centers[0] = designs[0];
            {
                static int clusterDedup = -1;
                int uniqueCount = 1;
                if (clusterDedup < 0)
                {
                    const char* cv = XSystem_environment("XGUI_PASS6_ZEROLEN");
                    clusterDedup = (cv && cv[0] == '0' && cv[1] == '\0') ? 0 : 1;
                }
                if (!clusterDedup)
                {
                    for (a = 1; a < clusterCount; ++a)
                    {
                        if (designs[a] - centers[a - 1] > 0.3f)
                            centers[a] = designs[a];
                        else
                            centers[a] = centers[a - 1];
                    }
                }
                else
                {
                    for (a = 1; a < clusterCount; ++a)
                    {
                        if (designs[a] - centers[uniqueCount - 1] > 0.3f)
                            centers[uniqueCount++] = designs[a];
                    }
                    clusterCount = uniqueCount;
                }
            }
            /* 簇 y 跨度重叠判据（W/w 拉丁折线防误修）：真塌缩墙的设
               计簇要么一簇跨全墙高（峨 U+5CE8 山部墙：一簇 {9.09} 两
               端点 y13.3~23.2，对侧簇 {9.97} 单端点 y22.1 落在其跨
               度内——重叠 0 >= 0.5x0 修复放行），要么两簇 y 跨度深度
               重叠；折线/弓形端点对（W@14: 16.59@y16.32 与
               16.00@y19.64；w@11 五处同构）两簇 y 各占 run 上下半、
               重叠为负——贪心互异列会把本属同一条折线的两端点撕到
               相邻列，笔画断裂（W 四笔变碎帽）。重叠 <0.5x 较小跨度
               即整组放弃修复、保持 sink 吸附位（亚像素墙交 AA/加浓
               曲线，与密度守卫"保守保留设计几何"同政策）。不加"每
               簇端点数 >=2"守卫：真墙对侧边常只有一端在 run 内（峨
               实测），该守卫会把墙连同误修一起错杀；不加位移上限
               兜底：其 0.75px 阈值低于 W/w 实测位移的事后测量口径
               （0.53/0.57px），只会错杀真墙的大相位推移。 */
            {
                for (a = 0; a < clusterCount; ++a)
                {
                    spanLo[a] = 1.0e9f;
                    spanHi[a] = -1.0e9f;
                }
                for (g = gStart; g < gEnd; ++g)
                {
                    int ca = -1;
                    float best = 1.0e9f;
                    if (pd[g] == 0.0f) continue;
                    for (i2 = 0; i2 < clusterCount; ++i2)
                    {
                        float dd = fabsf(pd[g] - centers[i2]);
                        if (dd < best)
                        {
                            best = dd;
                            ca = i2;
                        }
                    }
                    if (py[g] < spanLo[ca]) spanLo[ca] = py[g];
                    if (py[g] > spanHi[ca]) spanHi[ca] = py[g];
                }
                for (a = 0; a < clusterCount; ++a)
                {
                    for (i2 = a + 1; i2 < clusterCount; ++i2)
                    {
                        float lo = spanLo[a] > spanLo[i2] ? spanLo[a]
                                                          : spanLo[i2];
                        float hi = spanHi[a] < spanHi[i2] ? spanHi[a]
                                                          : spanHi[i2];
                        float lenA = spanHi[a] - spanLo[a];
                        float lenB = spanHi[i2] - spanLo[i2];
                        float smaller = lenA < lenB ? lenA : lenB;
                        if (hi - lo < 0.5f * smaller)
                        {
                            broken = 1;
                            break;
                        }
                    }
                    if (broken) break;
                }
                if (broken) continue;
            }
            /* 贪心分配互异半整列边：最近优先、单调不交叉。
               同缘噪声豁免（2026-10-09 页 0「收」丩竖断裂根修）：同一
               条缘线的多个端点因曲线端设计 x 散布（±0.3px）被 0.3 聚类
               撕成多簇（「收」丩左壁外缘 4 端点散布 131.17..131.73 撕成
               2 簇），round 后同落一列——贪心若按「墙双缘」强推互异
               （prev+1），第二簇被拽到相邻列与内缘撞列，环形自交蒸发
               （fitted 实证左壁 131.5/80.5→131.5/88.11 变
               132.5/80.5→132.5/88.5）。判据=冲突两簇的设计中心差：
               >=0.8px 是真墙双缘（峨 9.09/9.97=0.88、「即」
               13.016/13.891=0.875——掰开产出 1px 笔画）；<0.8px 是同缘
               噪声（c2 131.17/131.73=0.56），两簇同列延续（零长段在
               even-odd 下面积 0 无害，缘线不断）。 */
            for (a = 0; a < clusterCount; ++a)
            {
                float de = roundf(centers[a] - 0.5f) + 0.5f;
                if (de <= prevEdge + 0.5f)
                    de = (centers[a] - centers[a - 1] >= 0.8f)
                             ? prevEdge + 1.0f
                             : prevEdge;
                edges[a] = de;
                prevEdge = de;
            }
            /* 应用：stash 点随其设计簇的边；控制点随最近边。 */
            for (g = gStart; g < gEnd; ++g)
            {
                float target;
                if (pd[g] != 0.0f)
                {
                    float best = 1.0e9f;
                    target = px[g];
                    for (a = 0; a < clusterCount; ++a)
                    {
                        float dd = fabsf(pd[g] - centers[a]);
                        if (dd < best)
                        {
                            best = dd;
                            target = edges[a];
                        }
                    }
                }
                else
                {
                    target = px[g];
                    for (a = 0; a < clusterCount; ++a)
                        if (fabsf(px[g] - centers[a]) <= 0.3f)
                        {
                            target = edges[a];
                            break;
                        }
                }
                path->m_elements[pIdx[g]].m_x1 = target;
            }
        }
    }
    /* pass 7：autohint 零高横段展开（2026-10-10「确」口底横蒸发根修）。
       FT autohint（LIGHT+FORCE_AUTOHINT，>=13px 档）把 1px 横带的
       两条缘塌成同 y 折返段（「确」口底横：built 即为
       (425.62,353.5)→(427.27,353.5) 单线、无下缘——GRIDFIT=0 原生
       hinting 轮廓对照双缘分离完整），even-odd 下零面积=口不闭口。
       特征：同轮廓相邻两端点 |dy|<0.01、|dx|∈[1,4]、y 恰在半整线
       （autohint 网格特征）。展开=两点 y 各 ±0.5，使 even-odd 在
       [y-0.5,y+0.5] 覆盖一次。仅展开 1~4px 短段（长横带 autohint 不
       塌缩），全字库巡检把守。 */
    {
        /* 锚点序列：每元素的"有效端点"（MoveTo/LineTo=自身 m_x1,y1；
           CurveTo 端点在第二个 CurveToData）。相邻锚点构成几何边——
           含曲线段（autohint 把平直横编成 tame 曲线，「确」口底横
           左半即 C→C 端点对，朴素相邻元素判定被 CurveToData 阻断）。 */
        float ax[512];
        float ay[512];
        int ai[512];
        int aCont[512];
        int an = 0;
        int contourA = -1;
        for (i = 0; i < path->m_elementCount && an < 512; ++i)
        {
            XPainterPathElement* e = &path->m_elements[i];
            if (e->m_type == XPainterPathElement_MoveTo) ++contourA;
            if (e->m_type == XPainterPathElement_CurveToData)
            {
                if (i + 1 >= path->m_elementCount ||
                    path->m_elements[i + 1].m_type !=
                        XPainterPathElement_CurveToData)
                {
                    ax[an] = e->m_x1; ay[an] = e->m_y1;
                    ai[an] = i; aCont[an] = contourA; ++an;
                }
                continue;
            }
            if (e->m_type == XPainterPathElement_CurveTo) continue;
            ax[an] = e->m_x1; ay[an] = e->m_y1;
            ai[an] = i; aCont[an] = contourA; ++an;
        }
        for (i = 1; i < an; ++i)
        {
            float py1 = ay[i - 1];
            float py2 = ay[i];
            float dx = ax[i] - ax[i - 1];
            int iA = ai[i - 1];
            int iB = ai[i];
            if (aCont[i] != aCont[i - 1]) continue;
            if (fabsf(py2 - py1) >= 0.01f) continue;
            if (py1 != roundf(py1 - 0.5f) + 0.5f) continue;
            if (dx < 1.0f || dx > 4.0f) continue;
            path->m_elements[iA].m_y1 = py1 - 0.5f;
            path->m_elements[iB].m_y1 = py2 + 0.5f;
        }
    }
    if (droppedEdges > 0) denseHit = true;
    if (droppedEdges > 0) denseHit = true;
    for (i = 0; i < PAINTER_OUTLINE_CONTOUR_MAX; ++i)
        if (contourSkip[i]) denseHit = true;
    return denseHit;
}

#if XFONT_FT_ON
/* ========== FreeType smooth 字形光栅化（字形覆盖图唯一光栅化器） ==========
 * [已移除 2026-10-07] XFONT_FT_RASTER 双档门与旧自研面积子采样扫描线
 * 字形分支——按"FT 唯一轮廓字实现"裁定删除；字形 SW-AA 与 GPU 图集两处
 * 缓存未命中光栅化点只走本块。普通矢量路径填充不受影响，仍走
 * painterGlyphContoursAlphaCoverage。
 * 只换「XPainterPath → 8 位 alpha 覆盖图」这一段的光栅化器：成品路径
 * 经既有 painterPathBuildContours 展平后的顶点（网格对齐/斜切/展平
 * 口径全部不变）转 26.6 定点 FT_Outline（×64，饱和钳位，全部直线段
 * on 点），FT_Outline_Render DIRECT+AA 模式由捆绑 ftgrays 扫描覆盖
 * 率，gray_spans 回调直写既有覆盖缓冲（清零语义不变，这里只写覆盖
 * span）。填充规则 FT_OUTLINE_EVEN_ODD_FILL 与原扫描线同口径
 * （外轮廓+counter 内洞）。 */

/** @brief 进程级 FT_Library 的 painter 侧引用（P2.5 上移：单例本体、
 *         懒初始化与失败永久锁存都收敛在 XFontFt_library()，§2.2——
 *         初始化一次的成本口径不变；严禁逐字形初始化。XGui 文本绘制
 *         为单 UI 线程模型，与既有静态字形/路径缓存同口径，不加锁）。
 *         红线：库上挂着 XFontFt 家族槽 FT_Face，任何失败分支都不得
 *         FT_Done_FreeType（全工程零调用点，§2.2/§6）。 */
static FT_Library g_painterFtLibrary = NULL;
/** @brief 朝向自检通过；此后不再探测（库初始化成功与否由 XFontFt 锁存）。 */
static bool g_painterFtReady = false;
/** @brief 引库/自检失败即永久置位，后续字形整路回退旧扫描线。 */
static bool g_painterFtFailed = false;

/** @brief 浮点 → 26.6 定点（×64），带饱和钳位。
 *  @details FT_Pos 为 signed long；覆盖缓冲坐标本有界，仍钳进 ±2^31
 *           （26.6 安全带）防极端值/NaN 溢出（NaN 按下界处理）。四舍
 *           五入取最近整格点。 */
static FT_Pos painterFtPos26_6(float v)
{
    double d = (double)v * 64.0;
    if (!(d > -2147483648.0)) return (FT_Pos)-2147483648L;
    if (d > 2147483647.0) return (FT_Pos)2147483647L;
    return (FT_Pos)floor(d + 0.5);
}

/** @brief gray_spans 回调的直写目标描述。 */
typedef struct PainterFtSpanSink
{
    uint8_t* m_alpha;  /**< 覆盖缓冲（调用方已清零）。 */
    int m_width;       /**< 缓冲宽（像素）。 */
    int m_height;      /**< 缓冲高（像素）。 */
    bool m_binary;     /**< 非 AA 口径：覆盖≥128 记 255，否则留 0。 */
} PainterFtSpanSink;

/** @brief FT span 直写覆盖缓冲。
 *  @details ftgrays 的 raster 行号沿 FT y-up 约定（clip 盒第 0 行是
 *           底行），覆盖缓冲行 0 是顶行，故行号翻转。span 内覆盖值
 *           恒定，逐 span 常量填充；0 不写（保持调用方清零语义）。 */
static void painterFtGraySpans(int y, int count, const FT_Span* spans,
                               void* user)
{
    PainterFtSpanSink* sink = (PainterFtSpanSink*)user;
    int row;
    int i;
    if (!sink || !sink->m_alpha) return;
    row = sink->m_height - 1 - y;
    if (row < 0 || row >= sink->m_height) return;
    for (i = 0; i < count; ++i)
    {
        int x = (int)spans[i].x;
        int len = (int)spans[i].len;
        uint8_t value;
        uint8_t* line;
        if (x < 0)
        {
            len += x;
            x = 0;
        }
        if (x >= sink->m_width || len <= 0) continue;
        if (len > sink->m_width - x) len = sink->m_width - x;
        if (len <= 0) continue;
        value = sink->m_binary
                    ? (spans[i].coverage >= 128u ? 255u : 0u)
                    : spans[i].coverage;
        if (value == 0u) continue;
        line = sink->m_alpha + (size_t)row * (size_t)sink->m_width + x;
        XMemset(line, value, (size_t)len);
    }
}

/** @brief 已展平轮廓 → FT_Outline → DIRECT+AA 光栅化直写 alpha。
 *  @return FT 渲染成功返回 true；FT 未就绪/参数非法/渲染失败返回
 *          false（调用方回退旧扫描线，重清零后重光栅化）。 */
static bool painterFtCoverageRender(
    const PainterPathFillContour* contours, int contourCount, float offsetX,
    float offsetY, uint8_t* alpha, int width, int height, bool binary)
{
    PainterFtSpanSink sink;
    FT_Outline outline;
    FT_Raster_Params params;
    FT_Vector* points = NULL;
    unsigned char* tags = NULL;
    unsigned short* ftContours = NULL;
    int totalPoints = 0;
    int usedContours = 0;
    int pointIndex = 0;
    int c;
    int i;
    int ftError;
    /* 门用 library 而非 ready 标志：ready 在朝向自检通过后才置位，而
     * 自检本身也要走本函数——用 ready 当门会让自检恒失败（首字形起
     * 整路静默回退旧扫描线）。library 在自检前已由 XFontFt_library()
     * 引好（P2.5 单例上移，§2.2）。 */
    if (!g_painterFtLibrary || !contours || contourCount <= 0 || !alpha ||
        width <= 0 || height <= 0)
        return false;
    for (c = 0; c < contourCount; ++c)
        if (contours[c].m_count > 0 && contours[c].m_xs && contours[c].m_ys)
            totalPoints += contours[c].m_count;
    /* FT_Outline 的 n_points/n_contours 为 16 位；越界回退旧扫描线。 */
    if (totalPoints <= 0 || totalPoints > 65535)
        return false;
    points = (FT_Vector*)XMalloc_System((size_t)totalPoints *
                                        sizeof(*points));
    tags = (unsigned char*)XMalloc_System((size_t)totalPoints);
    ftContours = (unsigned short*)XMalloc_System(
        (size_t)contourCount * sizeof(*ftContours));
    if (!points || !tags || !ftContours)
    {
        if (points) XFree_System(points);
        if (tags) XFree_System(tags);
        if (ftContours) XFree_System(ftContours);
        return false;
    }
    for (c = 0; c < contourCount; ++c)
    {
        const PainterPathFillContour* contour = &contours[c];
        if (contour->m_count <= 0 || !contour->m_xs || !contour->m_ys)
            continue; /* 空轮廓跳过（端点索引随实有顶点重排）。 */
        ftContours[usedContours++] =
            (unsigned short)(pointIndex + contour->m_count - 1);
        for (i = 0; i < contour->m_count; ++i)
        {
            /* 覆盖缓冲坐标沿用覆盖光栅器（painterGlyphContoursAlpha-
             * Coverage，路径填充侧）的「整数=像素中心」口径：像素
             * i 的中心帧区间是 [i-0.5, i+0.5)。FT raster 单元 j 覆盖
             * [64j,64j+64)，故 x 平移 +0.5 对齐单元；y 镜像取
             * (height-0.5-by)，使缓冲行 r ↔ FT 单元 height-1-r（y-up
             * ↔ 行 0=顶）。网格对齐笔画（边沿落在 N+0.5）由此落成整
             * 行实覆盖，而不是被半覆盖稀释。 */
            points[pointIndex].x =
                painterFtPos26_6(contour->m_xs[i] + offsetX + 0.5f);
            points[pointIndex].y =
                painterFtPos26_6((float)height - 0.5f -
                                 (contour->m_ys[i] + offsetY));
            tags[pointIndex] = FT_CURVE_TAG_ON; /* 全直线段 on 点。 */
            ++pointIndex;
        }
    }
    XMemset(&outline, 0, sizeof(outline));
    outline.n_contours = (unsigned short)usedContours;
    outline.n_points = (unsigned short)pointIndex;
    outline.points = points;
    outline.tags = tags;
    outline.contours = ftContours;
    /* 与原自研扫描线同口径：奇偶填充（counter 内洞靠内外轮廓在同一条
     * 扫描线上共同参与奇偶配对；even-odd 与轮廓绕向无关，翻转 y 后
     * 绕向反转不影响结果）。 */
    outline.flags = FT_OUTLINE_EVEN_ODD_FILL;
    sink.m_alpha = alpha;
    sink.m_width = width;
    sink.m_height = height;
    sink.m_binary = binary;
    XMemset(&params, 0, sizeof(params));
    params.source = &outline;
    /* CLIP 标志必须带上：FT_Outline_Render 在 DIRECT 且无 CLIP 时会用
     * 轮廓 CBox 预设 clip_box（ftoutln.c），盖掉下面显式给的盒。 */
    params.flags = FT_RASTER_FLAG_DIRECT | FT_RASTER_FLAG_AA |
                   FT_RASTER_FLAG_CLIP;
    params.gray_spans = painterFtGraySpans;
    params.user = &sink;
    /* DIRECT 模式下 ftgrays 直接把 clip_box 当 raster 单元界（整数像
     * 素单位，非 26.6），span 行列号相对该盒——恰好就是缓冲坐标系。
     * 不设则 cbox 为空、零输出，必须给。 */
    params.clip_box.xMin = 0;
    params.clip_box.yMin = 0;
    params.clip_box.xMax = width;
    params.clip_box.yMax = height;
    ftError = FT_Outline_Render(g_painterFtLibrary, &outline, &params);
    XFree_System(points);
    XFree_System(tags);
    XFree_System(ftContours);
    return ftError == 0;
}

/** @brief 朝向像素验证：已知几何（中心帧 [0.5,2.5)² 方块，恰为 4x3
 *         缓冲的行 1/2、列 1/2 四个整像素）走同一条转换+光栅化管线，
 *         覆盖必须恰好落在缓冲行 1/2 的列 1/2——同时证明 y-up→图像行
 *         翻转与 +0.5 中心帧平移正确（镜像或平移缺失/重复都会落位
 *         不同）。失败即禁用 FT 路径整路回退，绝不带病出倒置字形。 */
static bool painterFtOrientationProbe(void)
{
    PainterPathFillContour contour;
    float xs[4] = { 0.5f, 2.5f, 2.5f, 0.5f };
    float ys[4] = { 0.5f, 0.5f, 2.5f, 2.5f };
    uint8_t alpha[12]; /* 4x3，毒化填充：期望外必须保持原值。 */
    contour.m_xs = xs;
    contour.m_ys = ys;
    contour.m_count = 4;
    contour.m_closed = true;
    XMemset(alpha, 0xAA, sizeof(alpha));
    if (!painterFtCoverageRender(&contour, 1, 0.0f, 0.0f, alpha, 4, 3,
                                 false))
        return false;
    /* 期望：行 1/2 的列 1/2 满覆盖；行 0 与列 0/3 保持 0xAA。 */
    return alpha[5] != 0u && alpha[6] != 0u &&
           alpha[9] != 0u && alpha[10] != 0u &&
           alpha[0] == 0xAAu && alpha[1] == 0xAAu &&
           alpha[2] == 0xAAu && alpha[3] == 0xAAu &&
           alpha[4] == 0xAAu && alpha[7] == 0xAAu &&
           alpha[8] == 0xAAu && alpha[11] == 0xAAu;
}

/** @brief 引共享 FT 库单例 + 朝向自检；失败永久回退（不重复尝试）。
 *  @details P2.5（§2.2）：库所有权上移 XFontFt——懒初始化与失败永久
 *           锁存都在 XFontFt_library() 内（初始化失败恒返回 NULL 永不
 *           重试），painter 只改引用共享句柄。自检失败只置 painter
 *           局部锁存、FT 光栅整路回退旧扫描线；库与其上的 XFontFt 家
 *           族槽 FT_Face 原样存活——共享化后在自检失败分支 FT_Done_
 *           FreeType 会令全部家族槽 face 悬空（UAF），阶段一独占期的
 *           Done 分支就此废除（全工程零调用点，§6 门禁）。 */
static bool painterGlyphFtEnsure(void)
{
    if (g_painterFtReady) return true;
    if (g_painterFtFailed) return false;
    g_painterFtLibrary = XFontFt_library();
    if (!g_painterFtLibrary)
    {
        /* 引库失败（XFontFt 已锁存，永不重试）：只置 painter 局部锁存。 */
        g_painterFtFailed = true;
        return false;
    }
    if (!painterFtOrientationProbe())
    {
        /* §2.2 UAF 红线：只置锁存回退旧扫描线，绝不 FT_Done_FreeType、
         * 不动共享库句柄（库非 painter 所有，且家族槽 face 挂在其上）。 */
        g_painterFtFailed = true;
        return false;
    }
    g_painterFtReady = true;
    return true;
}

/** @brief 字形覆盖图统一入口（两个缓存未命中光栅化点共用）。
 *  @details FT 是字形覆盖图的唯一光栅化器（旧扫描线回退分支已随
 *           XFONT_FT_RASTER 门移除）；库未就绪/朝向自检失败/渲染失败
 *           一律返回 false——调用方按绘制失败处理（family 槽 face 本就
 *           挂在同一 FT 库单例上，库不可用时轮廓 face 亦无从解析，
 *           本入口实际不可达失败仅剩防御语义）。binary=true 对应非
 *           AA 文本的二值口径（GPU 非 AA 文本），≥128 记 255。 */
static bool painterGlyphFtCoverage(const PainterPathFillContour* contours,
                                   int contourCount, float offsetX,
                                   float offsetY, uint8_t* alpha,
                                   int width, int height, bool binary)
{
    if (!painterGlyphFtEnsure())
        return false;
    return painterFtCoverageRender(contours, contourCount, offsetX, offsetY,
                                   alpha, width, height, binary);
}
#endif /* XFONT_FT_ON */

static bool painterDrawOutlineGlyphSoftwareAA(XPainter* painter, int x,
                                              int baselineY, uint32_t cp,
                                              uint32_t color, float scale,
                                              XFontOutlineGlyphMetrics*
                                                  outMetrics)
{
    XFontOutlineGlyphMetrics metrics;
    XImageTransform transform;
    XPainterPath path;
    PainterPathFillContour* contours = NULL;
    int contourCount = 0;
    int contourCapacity = 0;
    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
    float translateX = 0.0f;
    float translateY = 0.0f;
    float penX;
    float penY;
    float rasterScale;
    float devScale = 1.0f;
    bool pureScale = false;
    bool haveBounds = false;
    bool identity;
    int left;
    int top;
    int width;
    int height;
    int c;
    int i;
    uint8_t* alpha = NULL;
    bool ok = false;
    /* Runtime escape hatch for XFONT_TEXT_GRIDFIT: XGUI_TEXT_GRIDFIT=0
       forces alignment off, =1 forces it on, unset follows the compile
       macro. The glyph alpha cache key carries the gridfit bit, so
       toggling between renders cannot cross-contaminate cached
       bitmaps. Lives in the SW AA glyph path only. */
    static int gridfitOverride = -1;
    static int gridfitForced = -1;
    bool gridfit;
    int cacheBoldTier;  /**< 缓存身份：恒取真实字重档位，粗/常规必隔离。 */
    int synthBoldTier;  /**< 合成加浓：真 Bold 文件命中时归零（防双重加粗）。 */
    bool outlineDenseGlyph = false;
    if (gridfitOverride < 0)
    {
        const char* v = XSystem_environment("XGUI_TEXT_GRIDFIT");
        gridfitOverride = (v && v[0] == '0' && v[1] == '\0') ? 0 : 1;
        /* 显式 "1"=强制档（dpr≥2 免网格判定也被覆盖，bisect 保留）；
           未设=跟随宏但不强制。 */
        gridfitForced = (v && v[0] == '1' && v[1] == '\0') ? 1 : 0;
    }
    gridfit = (XFONT_TEXT_GRIDFIT != 0) && gridfitOverride != 0;
    /* [DPR 观感根修 2026-11-09 第二轮；探针摘除 2026-11-12] 当日用于切分
       「字形供给/SW-AA 光栅」两段的二分探针（dpr>1 一律 return false 降级
       fillPath）已整体删除——它把下方 DPR 设备像素快路径（pureScale 准入
       与 dpr≥2 免网格判定）压成死代码，行为与注释分叉。Qt 6.8
       qpaintengine_raster 的 hidpi 字形即「按 s->matrix 缩放进设备像素
       光栅化」，本函数快路径即该设计，回归锁见
       xgui_regression_test.c test_painter_dpr2_device_pixel_contract。
       dpr≥2 设备像素档关闭网格吸附：
       gridfit 把笔画端点/竖笔吸附到整数设备像素（2.x px 实芯化 → 每根
       笔画撑粗 0.5px+），与系统 Skia hidpi（无吸附亚像素 AA）同屏对照
       实测字重明显偏重（通知栏系统文字 vs 应用文字同帧取证：系统竖笔
       2px 平滑灰阶，我们 3~4px 黑实——line_compare.png）。Qt/Skia 在
       hidpi 均为无吸附渲染，吸附是低密度屏幕的锐度手段；dpr≥2 下关
       闭后笔画落亚像素位、AA 自然过渡。dpr=1 档（band0）逐位不动。
       XGUI_TEXT_GRIDFIT=1 强制档优先于本判定（bisect 保留）。 */
    if (gridfit && !gridfitForced &&
        painter->m_state.m_devicePixelRatio >= 2.0f)
        gridfit = false;
    /* 中字号档免网格对齐（2026-10-10「确」口不闭口终版根修）：13~19px
       的按钮/正文文字在 GRIDFIT 下反复出现口不闭口类结构损伤（底横
       蒸发、竖笔断裂——本日四轮像素级取证），而 GRIDFIT=0 对照位图
       逐次完整。网格对齐的收益（锐度）在此档不敌结构损伤；20px 以上
       笔画充裕不受影响。设备/桌面双端一致。
       DPR 注：本档阈值按逻辑 px（scale）键控——DPR 纯缩放下字形实际
       以 rasterScale（设备 px）光栅、笔画更充裕，损伤档边界理论上应
       按设备 px 重估；dpr≥2 已整体免网格（上方判定），本档仅 dpr<2
       可达。 */
    if (gridfit)
    {
        const XFontFace* gfFace = XFont_face(&painter->m_state.m_font);
        XFontFaceInfo gfInfo;
        if (gfFace &&
            XFontFace_info_base(gfFace, &painter->m_state.m_font,
                                &gfInfo) &&
            gfInfo.m_kind == XFontFace_Outline &&
            gfInfo.m_outline.unitsPerEm > 0)
        {
            double gfPx = (double)scale *
                (double)gfInfo.m_outline.unitsPerEm;
            if (gfPx < 20.0)  /* 13~19px 结构损伤档 + <=12px 小字同害
                                 （hint 行「动/即/时」右部断笔实证）：
                                 20px 以下全部免网格 */
                gridfit = false;
        }
    }
    cacheBoldTier = painterBoldTierForWeight(
        XFont_weight(&painter->m_state.m_font));
    synthBoldTier = cacheBoldTier;
    if (!painter || painter->m_deviceKind != XPainterDevice_Image ||
        !painter->m_image || !(scale > 0.0f) || !isfinite(scale))
        return false;
    /* [缓存身份与合成加浓解耦 2026-11-11] 真 Bold 文件命中时字形本就来自
       Bold 字库，不再叠 gamma 合成加浓（防双重加粗，恢复 m_ftRealBold 的
       原设计意图）——**只归零 synthBoldTier**。cacheBoldTier 恒保留真实
       字重档位：真 Bold 与常规是同一 face 下的两种字形，缓存键一旦跟着
       归零就又回到「先画谁谁赢」的串味（本轮字重隔离根修的立论）。
       无 Bold 文件回落 Regular 时 m_ftRealBold=false ⇒ 保留合成加浓，
       synthetic bold 路径不变。 */
    {
        XFontFaceInfo realBoldInfo;
        const XFontFace* boldFace = XFont_face(&painter->m_state.m_font);
        XMemset(&realBoldInfo, 0, sizeof(realBoldInfo));
        if (synthBoldTier > 0 && boldFace &&
            XFontFace_info_base(boldFace, &painter->m_state.m_font,
                                &realBoldInfo) &&
            realBoldInfo.m_kind == XFontFace_Outline &&
            realBoldInfo.m_outline.m_ftRealBold)
            synthBoldTier = 0;
    }
    if (!painterEffectiveTransform(&painter->m_state, &transform))
        return false;
    identity = painterMatrixIsIdentity(&transform);
    if (identity)
        ; /* translateX/Y 保持 0（单位变换无平移）。 */
    else if (painterMatrixTranslation(&transform, &translateX, &translateY))
        ; /* 纯平移：偏移已在 translateX/Y。 */
    else if (painter->m_state.m_devicePixelRatio != 1.0f &&
             painterMatrixUniformScale(&transform, &devScale))
    {
        /* DPR 纯缩放准入（Qt qpaintengine_raster.cpp:2757-2880：字形
           光栅化按 s->matrix 键控，缩放折叠进设备像素字号——「先放大
           再选字号」，LIGHT hinting 由此获得真设备 ppem 对齐）。仅
           状态 DPR≠1 放行：dpr=1 的世界/视图缩放保持旧 return false
           回退 fillPath（变换感知），逐位零回归。旋转/剪切/非等比
           仍回退。devScale 折进 rasterScale（下）与 alpha 缓存键的
           scale 通道，位图按设备像素尺寸存取。 */
        pureScale = true;
    }
    else
        return false;
    /* 设备空间笔点：identity/translation 与旧算式逐位一致（x+tx）；
       pureScale 时逻辑笔点经有效变换映射到设备坐标——逻辑笔点过整
       矩阵**一次**：penX = x*devScale + dx（对齐同文件 8x16 点阵 DPR
       分支 devOriginX 算式与 Qt qpaintengine_raster.cpp drawTextItem
       的 matrix.translate(p)→getGlyphPositions 口径）。旧式
       ((x+dx)*devScale 把已是设备域的 dx 又乘了一遍 devScale——
       dpr=2、dx=200 时笔点 420 对正确值 220（Qt68 对齐扫描 2026-11-12
       P0 实锤，曾致 dpr>1 且带平移的组合字形整体漂移）。
       XFONT_TEXT_GRIDFIT 的整像素吸附语义不变、吸附对象变为设备网格
       （设备空间取整）。rasterScale 传给 painterOutlineBuildPath：FT
       按 rasterScale 设备 px 加载字形（26.6 支持分数），路径落设备
       像素。 */
    rasterScale = pureScale ? scale * devScale : scale;
    penX = pureScale ? (float)x * devScale + transform.dx
                     : (float)x + translateX;
    penY = pureScale ? (float)baselineY * devScale + transform.dy
                     : (float)baselineY + translateY;
    if (gridfit)
    {
        penX = roundf(penX);
        penY = roundf(penY);
    }
#if XFONT_GLYPH_ALPHA_CACHE_ON && XFONT_GLYPH_ALPHA_CACHE_ENTRIES > 0 && \
    XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
    /* 缓存可用的前提：位图与笔点位置无关（设备空间口径）。单位变换恒
       可缓存；纯平移仅整数平移可缓存——小数平移移动亚像素原点，覆盖
       率逐像素不同；纯缩放仅当设备笔点仍落在整像素（如 dpr=2 × 整数
       逻辑笔点）才可缓存，分数缩放（1.25/1.5）各笔点亚像素相位不同，
       退回逐帧光栅。gridfit 开启时设备笔点已吸附为整数，位图按吸附
       后笔点构建、平移不变（同既有整数笔点不变性论证），可缓存。 */
    {
        int devPenXi = (int)penX;
        int devPenYi = (int)penY;
        bool cacheable =
            pureScale
                ? (penX == (float)devPenXi && penY == (float)devPenYi)
                : (identity ||
                   (translateX == (float)(int)translateX &&
                    translateY == (float)(int)translateY));
        const XFontFace* face = XFont_face(&painter->m_state.m_font);
        /* [字重进缓存身份 2026-11-11 根修] 此前真 Bold（XFontFt 字重变体
           槽）命中时把缓存档位**归零**，注释理由是「真 Bold 字形与常规
           字形共用缓存条目即正确：同一 face 同一字形只有一种呈现」——
           这个前提在 2026-10-08 引入「真 Bold 文件槽」后已失效：FT 后端
           按字重**换字体文件**（XFontOutlineCommon-Bold.otf），同一 face
           在 weight≥Bold 与常规下渲染出**两种不同字形**，共用一条缓存
           ⇒ 谁先画谁赢 ⇒ 字重在控件之间串味（现场实证：同一页同一码点
           「度」，一行竖笔 4px、另一行 2px）。
           对标 Qt 6.8（qfontengine.cpp）：字形缓存 m_glyphCaches 挂在
           **字体引擎**上，粗/常规因 fontDef.weight 不同 ⇒ 不同引擎 ⇒
           缓存天然隔离；本框架的 face 不按字重分实例，故**字重必须进
           缓存键**才能得到同样的隔离。
           键恒用 cacheBoldTier（真实字重档位）；「真 Bold 跳过合成加浓」
           另由 synthBoldTier 承担，两者解耦（见函数首注）。
           [合并注 2026-11-11；算术订正 2026-11-12] DPR 纯缩放把
           devScale 折进键的 scale 通道（rasterScale = scale*devScale，
           设备像素字号）：dpr=2 × 16px 字 → scaleKey = 32*65536 =
           0x200000，远离键位冲突窗口。painterOutlineScaleKey =
           round(scale×65536)：数值位侵入 bit27-28 合成粗体档需
           rasterScale ≥ 2048px（2^27/65536；旧注「8192px」算错——
           8192px 对应 bit29），侵入 bit30 gridFit 守卫需 ≥ 16384px，
           0xfffffffe 饱和钳制需 ≥ 65536px；真实 DPR（1.25/1.5/2/3）×
           真实字号（数百 px 内）均远不及 2048px，
           painterOutlineScaleKey 既有 1/65536 量化与饱和钳制对
           rasterScale 同样生效。
           [boldTier 幅度守卫 2026-11-12] 虽然真实 DPR×字号不可达
           2048px，仍按 bit30 同款给档位位加了 key < 0x08000000u 幅度
           守卫（见 painterOutlineCacheKey）：不加时 ≥2048px 病态字号
           的档位位熔进数值域（2048px 常规键与 tier1 粗同键、tier2 粗
           撞 4096px 常规键＝跨字号串味）；加守卫后该域退化为档位位
           丢弃、失败模式收敛，可达域（<2048px）键逐位不变。
           [noHint 档位 2026-11-14 B-1] 键再带 FT 加载实际档位（判据按
           rasterScale，与加载档一致）。 */
        uint32_t scaleKey = painterOutlineCacheKey(
            rasterScale, XFont_italic(&painter->m_state.m_font),
            gridfit,
            cacheBoldTier,
            painterGlyphHintTier(face, rasterScale));
        PainterGlyphAlphaCacheEntry* entry =
            cacheable ? painterGlyphAlphaCacheFind(face, cp, scaleKey,
                                                   devPenXi, devPenYi)
                      : NULL;
        if (entry)
        {
            if (outMetrics) *outMetrics = entry->m_metrics;
            if (cp == 0x4E0E && XSystem_environment("XGUI_GRIDFIT_DEBUG"))
                fprintf(stderr,
                        "GFDBG-CACHEHIT base=%d x=%d left=%d top=%d "
                        "w=%d h=%d scaleKey=%u ink=%08x\n",
                        baselineY, x, entry->m_left, entry->m_top,
                        entry->m_width, entry->m_height,
                        (unsigned)scaleKey,
                        (unsigned)painterApplyOpacity(
                            color, painter->m_state.m_opacity));
            /* 命中混合在设备笔点：存储位图本身已是设备像素尺寸，
               m_left/m_top 为相对设备笔点的偏移。 */
            painterGlyphAlphaBlend(painter, entry->m_alpha,
                                   devPenXi + entry->m_left,
                                   devPenYi + entry->m_top,
                                   entry->m_width, entry->m_height,
                                   painterApplyOpacity(
                                       color, painter->m_state.m_opacity));
            return true;
        }
    }
#endif /* XFONT_GLYPH_ALPHA_CACHE_ON && ... && XFONT_OUTLINE_CACHE_ENTRIES > 0 */
    /* XFONT_TEXT_GRIDFIT: snap the pen origin to whole device pixels so
       the sink-level endpoint snapping aligns strokes to the pixel grid.
       No-op for integer pens; fractional-translation frames (which never
       hit the bitmap cache above) are the ones that benefit. This is the
       only call site that opts in - the GPU and path-cache builds always
       pass gridFit=false. DPR 纯缩放：吸附已在前述设备笔点处执行，此处
       penX/penY 即设备坐标；rasterScale 使 FT 按设备像素字号加载
       （先放大再选字号，度量契约不变——outMetrics 仍为设计单位，调用
       方按各自逻辑 scale 换算步进/上伸）。 */
    if (!painterOutlineBuildPath(
            XFont_face(&painter->m_state.m_font), &painter->m_state.m_font,
            cp, rasterScale, penX, penY, &path, &metrics,
            XFont_italic(&painter->m_state.m_font)
                ? XPAINTER_SYNTHETIC_ITALIC_SHEAR : 0.0f,
            gridfit))
        return false;
    if (outMetrics) *outMetrics = metrics;
    {
        /* XPAINTER_TEXT_PATH_DEBUG="670D"（裸十六进制码点）诊断口：
         * 逐点打印建路径后（sink 端点吸附已生效）与网格对齐后的路径
         * 坐标——ref 遍（XGUI_TEXT_GRIDFIT=0）输出设计几何，两相对
         * 比 即可定位吞笔画的确切吸附点。巡检判据 D 证据链工具；无
         * 环境变量时零开销。 */
        static int pathDbgCp = -2;
        if (pathDbgCp == -2)
        {
            const char* spec = getenv("XPAINTER_TEXT_PATH_DEBUG");
            pathDbgCp = (spec && spec[0])
                            ? (int)strtoul(spec, NULL, 16)
                            : -1;
        }
        if (cp == (uint32_t)pathDbgCp)
        {
            uint32_t k;
            XPrintf("[pathdbg] U+%04X built:", (unsigned)cp);
            for (k = 0; k < (uint32_t)path.m_elementCount; ++k)
                XPrintf(" %c%.2f/%.2f(%.2f)",
                        path.m_elements[k].m_type ==
                                XPainterPathElement_MoveTo
                            ? 'M'
                            : (path.m_elements[k].m_type ==
                                       XPainterPathElement_LineTo
                                   ? 'L'
                                   : (path.m_elements[k].m_type ==
                                              XPainterPathElement_CurveTo
                                          ? 'C'
                                          : 'D')),
                        path.m_elements[k].m_x1, path.m_elements[k].m_y1,
                        path.m_elements[k].m_x2);
            XPrintf("\n");
        }
        if (gridfit)
        {
            outlineDenseGlyph = painterOutlineGridFitStrokesY(&path);
            if (cp == (uint32_t)pathDbgCp)
            {
                uint32_t k;
                XPrintf("[pathdbg] U+%04X fitted:", (unsigned)cp);
                for (k = 0; k < (uint32_t)path.m_elementCount; ++k)
                    XPrintf(" %c%.2f/%.2f(%.2f)",
                            path.m_elements[k].m_type ==
                                    XPainterPathElement_MoveTo
                                ? 'M'
                                : (path.m_elements[k].m_type ==
                                           XPainterPathElement_LineTo
                                       ? 'L'
                                       : (path.m_elements[k].m_type ==
                                                  XPainterPathElement_CurveTo
                                              ? 'C'
                                              : 'D')),
                            path.m_elements[k].m_x1,
                            path.m_elements[k].m_y1,
                            path.m_elements[k].m_x2);
                XPrintf("\n");
            }
        }
    }
    ok = painterPathBuildContours(&path, 0.0f, 0.0f, &contours,
                                  &contourCount, &contourCapacity);
    XPainterPath_deinit(&path);
    if (!ok) return false;
    for (c = 0; c < contourCount; ++c)
    {
        const PainterPathFillContour* contour = &contours[c];
        for (i = 0; i < contour->m_count; ++i)
        {
            float xValue = contour->m_xs[i];
            float yValue = contour->m_ys[i];
            if (!haveBounds)
            {
                minX = maxX = xValue;
                minY = maxY = yValue;
                haveBounds = true;
            }
            else
            {
                if (xValue < minX) minX = xValue;
                if (xValue > maxX) maxX = xValue;
                if (yValue < minY) minY = yValue;
                if (yValue > maxY) maxY = yValue;
            }
        }
    }
    if (!haveBounds)
    {
        painterPathFillContoursFree(&contours, &contourCount,
                                    &contourCapacity);
#if XFONT_GLYPH_ALPHA_CACHE_ON && XFONT_GLYPH_ALPHA_CACHE_ENTRIES > 0 && \
    XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
        /* 空白字形（如空格）同样入缓存：1×1 零覆盖位图绘制不出任何
           像素，但能让后续帧在此直接命中（度量一并返回），不再逐帧
           重走字库解码（对齐 Qt QFontEngine 对空白字形也缓存的行为）。
           可缓存前提与位图路径一致：设备空间口径——单位/整数平移，
           或纯缩放下设备笔点为整数（与查找块同一判据）。 */
        {
            int devPenXi = (int)penX;
            int devPenYi = (int)penY;
            bool cacheable =
                pureScale
                    ? (penX == (float)devPenXi && penY == (float)devPenYi)
                    : (identity ||
                       (translateX == (float)(int)translateX &&
                        translateY == (float)(int)translateY));
            if (cacheable)
            {
                static const uint8_t blank = 0;
                PainterGlyphAlphaCacheEntry* slot =
                    painterGlyphAlphaCacheSlot();
                painterGlyphAlphaCacheStore(
                    slot, XFont_face(&painter->m_state.m_font), cp,
                    painterOutlineCacheKey(
                        rasterScale, XFont_italic(&painter->m_state.m_font),
                        gridfit, cacheBoldTier,
                        painterGlyphHintTier(
                            XFont_face(&painter->m_state.m_font),
                            rasterScale)), /* 真实字重档位 + noHint 档位，
                                              与查找键同口径（2026-10-09
                                              存取不对称修复 + 2026-11-11
                                              字重进缓存键 + 2026-11-14 B-1
                                              noHint 档位）；scale 通道已折入
                                              rasterScale（DPR）。 */
                    &metrics, devPenXi, devPenYi,
                    0, 0, 1, 1, &blank);
            }
        }
#endif
        return true; /* 空白字形：无覆盖。 */
    }
    left = painter8x16FloorInt(minX);
    top = painter8x16FloorInt(minY);
    width = painter8x16CeilInt(maxX) - left;
    height = painter8x16CeilInt(maxY) - top;
    if (width <= 0 || height <= 0 ||
        (size_t)width > SIZE_MAX / (size_t)height)
    {
        painterPathFillContoursFree(&contours, &contourCount,
                                    &contourCapacity);
        return width <= 0 || height <= 0;
    }
    alpha = (uint8_t*)XMalloc_System((size_t)width * (size_t)height);
    if (!alpha)
    {
        painterPathFillContoursFree(&contours, &contourCount,
                                    &contourCapacity);
        return false;
    }
    XMemset(alpha, 0, (size_t)width * (size_t)height);
    /* 缓存未命中才到达此处；FreeType smooth 光栅化器产出同一 8 位覆盖
       图（binary=false 即 AA 灰度口径）。FT 是唯一字形光栅化器——
       旧扫描线回退分支已随 XFONT_FT_RASTER 门移除，失败按绘制失败
       处理（不写出半成品覆盖）。 */
    ok = painterGlyphFtCoverage(contours, contourCount, -(float)left,
                                -(float)top, alpha, width, height, false);
    if (!ok && XSystem_environment("XGUI_GRIDFIT_DEBUG"))
        fprintf(stderr, "GFDBG-FTFAIL cp=U+%04X\n", (unsigned)cp);
    painterPathFillContoursFree(&contours, &contourCount, &contourCapacity);
    if (ok && gridfit)
    {
        /* XFONT_TEXT_GRIDFIT diagonal-stroke reinforcement. At 16px a
           slanted stroke (撇/捺/提/钩) is 1-1.5 design px wide, so its
           per-row coverage sits mid-scale and every pixel renders as
           ~50% gray - the "muddy diagonals" the user sees. An interior
           pixel of a diagonal has its vertical neighbours covered too,
           while a true AA boundary pixel borders empty rows. For every
           mid-coverage pixel whose two vertical neighbours are both
           >= half coverage, lift the pixel: the stroke body reads
           solid while the outer AA boundary keeps its smooth ramp.
           Horizontal/vertical strokes are already snapped solid by
           painterOutlineGridFitStrokesY and keep coverage >= 255, so
           they are untouched by the mid-scale gate. */
        int prow;
        for (prow = 1; prow < height - 1; ++prow)
        {
            uint8_t* rowUp = alpha + (size_t)(prow - 1) * (size_t)width;
            uint8_t* rowMid = alpha + (size_t)prow * (size_t)width;
            uint8_t* rowDown = alpha + (size_t)(prow + 1) * (size_t)width;
            int pcol;
            for (pcol = 0; pcol < width; ++pcol)
            {
                unsigned mid = rowMid[pcol];
                unsigned lifted;
                if (mid < 64u || mid >= 208u) continue;
                if (rowUp[pcol] < 128u || rowDown[pcol] < 128u) continue;
                lifted = mid * 2u;
                if (lifted > 240u) lifted = 240u;
                rowMid[pcol] = (uint8_t)lifted;
            }
        }
    }
    if (ok && synthBoldTier > 0)
    {
        /* 合成粗体 = b1588cd5 时代的文本对比曲线：粗体字重走激进
           gamma-3.2 覆盖率曲线（用户目测认可"这就是粗体该有的浓度"），
           常规字重保持 gamma-1.4。纯逐像素曲线，无膨胀——宽度来自
           加浓后的 AA 肩部被读作笔画本体，间隙保持设计距离，密集
           字形无法焊接。一张 256 项 LUT，对所有文字统一施加。 */
        uint8_t* scratch =
            (uint8_t*)XMalloc_System((size_t)width * (size_t)height);
        if (scratch)
        {
            int tier = synthBoldTier;
            int prow;
            int pcol;
            /* 小字形（标点：* , ; ? { 与 CJK 部首）几乎没有内部间隙，
               膨胀会把它们焊成黑团。以墨密度预判焊接：统计位图内覆盖
               ≥1/2 的像素，占比超 45%（团块：* , ; ? { 亻 彑）的字形
               无法承受膨胀——钳到仅提底。常规汉字在此字号下远低于
               35%。 */
            {
                unsigned inkCount = 0;
                unsigned total = (unsigned)width * (unsigned)height;
                int inkW = metrics.xMax - metrics.xMin;
                int inkH = metrics.yMax - metrics.yMin;
                for (prow = 0; prow < height; ++prow)
                {
                    uint8_t* row = alpha + (size_t)prow * (size_t)width;
                    for (pcol = 0; pcol < width; ++pcol)
                        if (row[pcol] >= 128u) ++inkCount;
                }
                if (inkCount * 100u > total * 45u) tier = 0;
                if ((inkW < 6 || inkH < 6) && tier > 0) tier = 1;
            }
            if (outlineDenseGlyph) tier = (tier > 1) ? 1 : 0;
            /* 合成粗体 = b1588cd5 时代的文本对比曲线：粗体字重走激进
               gamma-3.2 覆盖率曲线（用户目测认可"这就是粗体该有的浓
               度"），常规字重保持 gamma-1.4。纯逐像素曲线，无膨胀——
               宽度来自加浓后的 AA 肩部被读作笔画本体，间隙保持设计
               距离，密集字形无法焊接。一张 256 项 LUT，对所有文字
               统一施加。 */
            {
                static uint8_t boldLut[256];
                static int boldLutReady = 0;
                if (!boldLutReady)
                {
                    for (pcol = 0; pcol < 256; ++pcol)
                    {
                        double v = pow((double)pcol / 255.0,
                                       10.0 / 32.0); /* gamma 3.2 */
                        unsigned lifted = (unsigned)(v * 255.0 + 0.5);
                        boldLut[pcol] =
                            (uint8_t)((lifted > 255u) ? 255u : lifted);
                    }
                    boldLutReady = 1;
                }
                for (prow = 0; prow < height; ++prow)
                {
                    uint8_t* row = alpha + (size_t)prow * (size_t)width;
                    for (pcol = 0; pcol < width; ++pcol)
                        row[pcol] = boldLut[row[pcol]];
                }
            }
            XFree_System(scratch);
        }
    }
    if (ok)
    {
        uint32_t ink = painterApplyOpacity(color, painter->m_state.m_opacity);
#if XFONT_GLYPH_ALPHA_CACHE_ON && XFONT_GLYPH_ALPHA_CACHE_ENTRIES > 0 && \
    XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
        /* 缓存可按时把位图转存为笔点相对坐标（path 以绝对笔位搭建，
           减去平移即得到与位置无关的偏移）。DPR 纯缩放：path/位图/
           left/top 均已是设备像素，偏移相对设备笔点；键 scale 通道
           折入 devScale（与查找块同一 rasterScale）。 */
        {
            int devPenXi = (int)penX;
            int devPenYi = (int)penY;
            bool cacheable =
                pureScale
                    ? (penX == (float)devPenXi && penY == (float)devPenYi)
                    : (identity ||
                       (translateX == (float)(int)translateX &&
                        translateY == (float)(int)translateY));
            if (cacheable)
            {
                const XFontFace* face =
                    XFont_face(&painter->m_state.m_font);
                PainterGlyphAlphaCacheEntry* slot =
                    painterGlyphAlphaCacheSlot();
                /* 存储失败（缓存满/超限/内存不足）仅放弃复用，
                   本帧照常绘制。 */
                painterGlyphAlphaCacheStore(
                    slot, face, cp,
                    painterOutlineCacheKey(
                        rasterScale, XFont_italic(&painter->m_state.m_font),
                        gridfit, cacheBoldTier,
                        painterGlyphHintTier(face,
                                             rasterScale)), /* 与查找键
                                              同口径（字重进缓存键
                                              2026-11-11 + noHint 同按
                                              rasterScale 判 B-1）。 */
                    &metrics, devPenXi, devPenYi,
                    left - devPenXi, top - devPenYi,
                    width, height, alpha);
            }
        }
#endif /* XFONT_GLYPH_ALPHA_CACHE_ON && ... && XFONT_OUTLINE_CACHE_ENTRIES > 0 */
        if (cp == 0x4E0E && XSystem_environment("XGUI_GRIDFIT_DEBUG"))
            fprintf(stderr,
                    "GFDBG-SWBLEND base=%d pen=%d left=%d top=%d w=%d "
                    "h=%d gridfit=%d tier=%d dense=%d\n",
                    baselineY, x, left, top, width, height, (int)gridfit,
                    synthBoldTier, (int)outlineDenseGlyph);
        painterGlyphAlphaBlend(painter, alpha, left, top, width, height,
                               ink);
    }
    XFree_System(alpha);
    return ok;
}

static bool painterDrawOutlineGlyph(XPainter* painter, int x, int baselineY,
                                    uint32_t cp, uint32_t color, float scale,
                                    XFontOutlineGlyphMetrics* outMetrics,
                                    XPainterPath* reusablePath)
{
    XPainterPath localPath;
    XPainterPath* path;
    PainterOutlinePathSink context;
    XFontOutlineSink sink;
    XFontOutlineGlyphMetrics metrics;
    const XFontFace* face;
#if XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
    PainterOutlinePathCacheEntry* cached = NULL;
#endif /* XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0 */
    bool ok;
    if (!painter || scale <= 0.0f || !isfinite(scale)) return false;
    /* TextAntialiasing（默认开启）时优先软件灰度光栅（与 GPU 图集同源，
       软/GPU 逐像素一致）；不支持的情形（复杂变换等）回退 fillPath。 */
    if (painter8x16CanAntialias(painter) &&
        painter->m_deviceKind == XPainterDevice_Image &&
        painterDrawOutlineGlyphSoftwareAA(painter, x, baselineY, cp, color,
                                          scale, outMetrics))
        return true;
    if (XSystem_environment("XGUI_GRIDFIT_DEBUG"))
        fprintf(stderr, "GFDBG-FALLBACK cp=U+%04X x=%d base=%d\n",
                (unsigned)cp, x, baselineY);
    face = XFont_face(&painter->m_state.m_font);
#if XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
    /* The cache stores user-space paths rooted at (0, 0).  Only use it for
       the software image backend: picture paths are handed to a high-level
       recorder and must retain their original per-call coordinates. */
    if (painter->m_deviceKind == XPainterDevice_Image && face &&
        face->m_family && face->m_family[0])
        cached = painterOutlineCacheLoad(face, &painter->m_state.m_font, cp,
                                         scale);
    if (cached)
    {
        if (outMetrics) *outMetrics = cached->m_metrics;
#if XPAINTER_BRUSH_ON
        if (painter->m_deviceKind != XPainterDevice_Image)
        {
            ok = XPainter_save(painter);
            if (ok)
            {
                XPainter_setBrush(painter, color);
                ok = XPainter_fillPath(painter, &cached->m_path);
                if (!XPainter_restore(painter)) ok = false;
            }
        }
        else
        {
            XPainterBrush savedBrush = painter->m_state.m_brush;
            uint32_t savedBrushColor = painter->m_state.m_brushColor;
            painter->m_state.m_brushColor = color;
            painter->m_state.m_brush.m_color = color;
            painter->m_state.m_brush.m_style = XPainterBrushStyle_SolidPattern;
            XMemset(&painter->m_state.m_brush.m_gradient, 0,
                   sizeof(painter->m_state.m_brush.m_gradient));
            ok = painterPathDraw(painter, &cached->m_path, true, false,
                                 (float)x, (float)baselineY);
            painter->m_state.m_brush = savedBrush;
            painter->m_state.m_brushColor = savedBrushColor;
        }
#else
        if (painter->m_deviceKind != XPainterDevice_Image)
        {
            ok = XPainter_save(painter);
            if (ok)
            {
                painter->m_state.m_brushColor = color;
                ok = XPainter_fillPath(painter, &cached->m_path);
                if (!XPainter_restore(painter)) ok = false;
            }
        }
        else
        {
            uint32_t savedBrushColor = painter->m_state.m_brushColor;
            painter->m_state.m_brushColor = color;
            ok = painterPathDraw(painter, &cached->m_path, true, false,
                                 (float)x, (float)baselineY);
            painter->m_state.m_brushColor = savedBrushColor;
        }
#endif /* XPAINTER_BRUSH_ON */
        if (cp == 0x4E0E && XSystem_environment("XGUI_GRIDFIT_DEBUG"))
            fprintf(stderr, "GFDBG-OLDCACHE base=%d x=%d\n", baselineY, x);
        return ok;
    }
#endif /* XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0 */
    XMemset(&metrics, 0, sizeof(metrics));
    path = reusablePath ? reusablePath : &localPath;
    if (reusablePath)
        painterOutlinePathReset(path);
    else
        XPainterPath_init(path);
    context.m_path = path;
    context.m_originX = (float)x;
    context.m_baselineY = (float)baselineY;
    context.m_scale = scale;
    /* Legacy fallback branch: grid-fit (XFONT_TEXT_GRIDFIT) is a SW-AA-only
       knob. With m_gridFit=false the sink snap helpers short-circuit and
       never read m_shear on this path. */
    context.m_gridFit = false;
    XMemset(&sink, 0, sizeof(sink));
    sink.userData = &context;
    sink.moveTo = painterOutlineMoveTo;
    sink.lineTo = painterOutlineLineTo;
    sink.quadTo = painterOutlineQuadTo;
    sink.cubicTo = painterOutlineCubicTo;
    sink.close = painterOutlineClose;
    /* P2.5 换点（§8）：本分支在 TextAntialiasing 关/非 Image 记录器
       后端/轮廓缓存关闭时是主绘制路径，函数自带 scale 形参——FT 档
       必须同供 hinted 轮廓，否则与缓存路径渲染不一致（静默退化为
       scale=1.0 无 hint 轮廓）。无字号载体的 face 默认实现转发旧槽。 */
    ok = XFontFace_loadOutlineGlyphScaled_base(
        XFont_face(&painter->m_state.m_font), &painter->m_state.m_font,
        scale, cp, &metrics, &sink);
    if (!ok)
    {
        /* 缺字形代理回退（同 painterOutlineBuildPath 口径）：清空半途
           路径后改用 ASCII 代理字形重建。 */
        uint32_t proxy = painterGlyphProxyCodepoint(cp);
        if (proxy != cp)
        {
            if (reusablePath)
                painterOutlinePathReset(path);
            else
            {
                XPainterPath_deinit(path);
                XPainterPath_init(path);
            }
            XMemset(&metrics, 0, sizeof(metrics));
            ok = XFontFace_loadOutlineGlyphScaled_base(
                XFont_face(&painter->m_state.m_font),
                &painter->m_state.m_font, scale, proxy, &metrics, &sink);
        }
    }
    if (outMetrics) *outMetrics = metrics;
    if (ok && XPainterPath_elementCount(path) > 0)
    {
        /* Text color is an operation parameter. Only the brush state is
           changed temporarily; saving the complete painter would copy the
           font and clip region for every glyph. */
#if XPAINTER_BRUSH_ON
        if (painter->m_deviceKind != XPainterDevice_Image)
        {
            ok = XPainter_save(painter);
            if (ok)
            {
                XPainter_setBrush(painter, color);
                ok = XPainter_fillPath(painter, path);
                if (!XPainter_restore(painter)) ok = false;
            }
        }
        else
        {
            XPainterBrush savedBrush = painter->m_state.m_brush;
            uint32_t savedBrushColor = painter->m_state.m_brushColor;
            painter->m_state.m_brushColor = color;
            painter->m_state.m_brush.m_color = color;
            painter->m_state.m_brush.m_style = XPainterBrushStyle_SolidPattern;
            XMemset(&painter->m_state.m_brush.m_gradient, 0,
                   sizeof(painter->m_state.m_brush.m_gradient));
            ok = XPainter_fillPath(painter, path);
            painter->m_state.m_brush = savedBrush;
            painter->m_state.m_brushColor = savedBrushColor;
        }
#else
        if (painter->m_deviceKind != XPainterDevice_Image)
        {
            ok = XPainter_save(painter);
            if (ok)
            {
                painter->m_state.m_brushColor = color;
                ok = XPainter_fillPath(painter, path);
                if (!XPainter_restore(painter)) ok = false;
            }
        }
        else
        {
            uint32_t savedBrushColor = painter->m_state.m_brushColor;
            painter->m_state.m_brushColor = color;
            ok = XPainter_fillPath(painter, path);
            painter->m_state.m_brushColor = savedBrushColor;
        }
#endif /* XPAINTER_BRUSH_ON */
    }
    if (!reusablePath)
        XPainterPath_deinit(path);
    return ok;
}
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */

static int painter8x16GlyphAdvance(const XFontGlyphDsc* dsc,
                                   const PainterBitmapFontTable* table,
                                   float scale)
{
    float value;
    if (dsc && dsc->adv_w != 0u) {
        value = ((float)dsc->adv_w / 16.0f) * scale;
        return value < 1.0f ? 1 : (int)(value + 0.5f);
    }
    return painter8x16Metric(table ? table->m_width : 0, scale);
}

/** @brief [字距接线 2026-10-07] Qt 口径的字距附加量：letterSpacing
 *         逐字形附加（百分比档按本字形步进的比例增量，100=不变；
 *         绝对档按像素值），wordSpacing 仅空格字形后附加像素值。
 *         缺省（标志未置/值为 0/100）零附加，存量行为零扰动。
 *         kerning 暂无 kern 表应用点（见 XFont.h m_kerning 注）。 */
static int painterFontExtraAdvance(const XFont* font, int baseAdvance,
                                   uint32_t cp)
{
    int extra = 0;
    if (!font || cp < 0x20u)
        return 0;
    if (font->m_letterSpacing)
    {
        if (font->m_letterSpacingType == XFont_AbsoluteSpacing)
        {
            float v = font->m_letterSpacingValue;
            extra += (int)(v + (v >= 0.0f ? 0.5f : -0.5f));
        }
        else if (font->m_letterSpacingValue != 100.0f)
        {
            extra += (int)((float)baseAdvance *
                           (font->m_letterSpacingValue - 100.0f) / 100.0f +
                           0.5f);
        }
    }
    if (cp == (uint32_t)' ' && font->m_wordSpacing)
    {
        float v = font->m_wordSpacingValue;
        extra += (int)(v + (v >= 0.0f ? 0.5f : -0.5f));
    }
    return extra;
}

static int painterCodepointAdvanceBase(const XFont* font,
                                       const PainterBitmapFontTable* table,
                                       float scale, uint32_t cp)
{
#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
    if (table && table->m_bpp == 0)
        return painterOutlineGlyphAdvance(font, cp, table, scale);
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */
    XFontGlyphDsc dsc;
    const XFontFace* face = XFont_face(font);
    int cached;
#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
    /* 对标：步进缓存的三个入口随轮廓后端一起裁剪（定义在
       XFONT_OUTLINE_ON && XPAINTER_PATH_ON 块内）；点阵路径在全
       裁剪配置下退回逐次解码，与引入缓存前的行为一致——缓存仅是
       性能优化，不改变度量结果。noHint 档位入键（2026-11-14 B-1）：
       点阵路径的步进与 FT hint 档无关，非 FT/点阵 face 档位恒
       false（键位 0），档位仅在 FT 轮廓 face 上分化。字重另由
       进步进缓存条目的 m_weight 隔离（2026-11-11 字重进缓存身份）。 */
    uint32_t scaleKey = painterGlyphScaleKey(
        scale, painterGlyphHintTier(face, scale));
    if (painterGlyphAdvanceCacheGet(face, cp, scaleKey,
                                    font ? XFont_weight(font) : 0,
                                    &cached))
        return cached;
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */
    if (XFontFace_loadBitmapGlyph_base(face, font, cp, &dsc, NULL, 0))
    {
        cached = painter8x16GlyphAdvance(&dsc, table, scale);
    }
    else
    {
        /* 缺字形代理回退（与绘制路径同口径）：点阵字库未收录的码点
           先试 ASCII 代理字形步进，仍失败按表宽空白占位。 */
        uint32_t proxy = painterGlyphProxyCodepoint(cp);
        if (proxy != cp &&
            XFontFace_loadBitmapGlyph_base(face, font, proxy, &dsc, NULL, 0))
            cached = painter8x16GlyphAdvance(&dsc, table, scale);
        else
            cached = painter8x16Metric(table ? table->m_width : 0, scale);
    }
#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
    painterGlyphAdvanceCachePut(face, cp, scaleKey,
                                font ? XFont_weight(font) : 0, cached);
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */
    return cached;
}

/** @brief 步进 + 字距附加（度量/断行/绘制三路共用的唯一入口口径）。 */
static int painterCodepointAdvance(const XFont* font,
                                   const PainterBitmapFontTable* table,
                                   float scale, uint32_t cp)
{
    int base = painterCodepointAdvanceBase(font, table, scale, cp);
    return base + painterFontExtraAdvance(font, base, cp);
}

static bool painterLoadGlyph(const XFont* font, uint32_t cp,
                             PainterBitmapFontTable* table,
                             XFontGlyphDsc* dsc, unsigned char* data,
                             size_t dataSize)
{
    XFontFaceInfo faceInfo;
    const XFontFace* face;
    if (!table || !dsc || !data || !(face = XFont_face(font)))
        return false;
    if (!XFontFace_loadBitmapGlyph_base(face, font, cp, dsc, data, dataSize))
    {
        /* 缺字形代理回退（与 outline 路径同口径）：点阵字库未收录的
           码点改用 ASCII 代理字形。 */
        uint32_t proxy = painterGlyphProxyCodepoint(cp);
        if (proxy == cp ||
            !XFontFace_loadBitmapGlyph_base(face, font, proxy, dsc, data,
                                            dataSize))
            return false;
    }
    XMemset(&faceInfo, 0, sizeof(faceInfo));
    if (!XFontFace_info_base(face, font, &faceInfo) ||
        faceInfo.m_kind != XFontFace_Bitmap)
        return false;
    table->m_width = dsc->box_w;
    table->m_height = dsc->box_h;
    table->m_rowBytes = XFontFace_bitmapGlyphRowBytes_base(
        face, font, dsc, faceInfo.m_bitmap.m_bpp);
    table->m_bpp = faceInfo.m_bitmap.m_bpp;
    return table->m_width > 0 && table->m_height > 0 && table->m_rowBytes > 0;
}

#if XPLATFORMINTEGRATION_ON && XGPU_ON
/**
 * @brief      把文本逻辑坐标换算成 GPU 设备坐标。
 * @details    GPU 文本快速路径只支持单位或纯平移变换（子控件经
 *             translate 定位）：单位变换原样返回；纯平移把平移量加到
 *             逻辑坐标上。其它变换（旋转/缩放/错切）返回 false，由调用
 *             方整帧降级软件。三个 GPU 文本入口（drawText、
 *             drawTextRect 经 drawCodepoint、drawGlyph）统一走本换算，
 *             避免坐标双重平移或遗漏平移。
 * @return     true 已换算；false 变换不受支持（调用方应降级）。
 */
/** @brief GPU 文本亚像素相位守恒闸（XGPU_TEXT_PHASE，缺省开）。
 * @details 缺省开=分数平移下 GPU 文本回退软件路径（与 SW 逐像素同源）；
 *          显式 "0" 恢复旧行为（截断平移取整相位，省 CPU 但像素不同源）。 */
static bool xpainter_gpu_text_phase_guard_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_TEXT_PHASE");
        requested = !(value && *value && value[0] == '0' && value[1] == 0);
    }
    return requested != 0;
}

static bool painterGpuTextDevicePoint(const XPainter* self, int x, int y,
                                      int* outX, int* outY)
{
    XImageTransform transform;
    if (!self || !outX || !outY) return false;
    if (!painterEffectiveTransform(&self->m_state, &transform))
        return false;
    if (painterMatrixIsIdentity(&transform))
    {
        *outX = x;
        *outY = y;
        return true;
    }
    {
        float dx = 0.0f;
        float dy = 0.0f;
        if (!painterMatrixTranslation(&transform, &dx, &dy))
            return false;
        /* 亚像素相位守恒（2026-11-01 订正）：GPU 字形图集按**整数相位**
           光栅（轮廓在 (0,0) 建、覆盖图与落点无关），分数平移若直接
           截断（`(int)dx`）会丢掉相位 ⇒ 与 SW 路径（在笔点位置光栅、
           覆盖率含相位）渲染出不同像素（板端实测：残差结构性差异的
           字形末行整段缺失/多出）。
           SW 侧对同一情形同样拒绝缓存（「小数平移移动亚像素原点，覆盖
           率逐像素不同」）⇒ 口径统一：**分数平移下 GPU 文本回退软件
           路径**（与 SW 逐像素同源），不在 GPU 侧伪造整数相位。
           代价：分数落点的字形走软件路径（经暂存画布），GPU 臂 CPU
           回升（板端 6.2%→7.6% 单核）。回退口 XGPU_TEXT_PHASE=0
           恢复「截断相位」旧行为（省 CPU、像素不同源）。 */
        if (xpainter_gpu_text_phase_guard_requested() &&
            (dx != (float)(int)dx || dy != (float)(int)dy))
            return false;
        *outX = x + (int)dx;
        *outY = y + (int)dy;
    }
    return true;
}

/**
 * @brief      计算字形覆盖图的 GPU 图集键。
 * @details    由字体 face 指针、码点、缩放键与覆盖内容 flags 混合出
 *             64 位键；face 指针按 (family, styleStrategy) 从注册表
 *             解析（XFontFace_find，进程内稳定单例），因此键还必须
 *             覆盖「同 face 下改变覆盖内容」的其余维度——flags：
 *             bit0=AA 灰度覆盖（AA 与非 AA 边缘半覆盖不同，历史上
 *             曾因共用键致非 AA 命中 AA 残留），bit1=合成斜体
 *             （outline 路径把 XPAINTER_SYNTHETIC_ITALIC_SHEAR 烘进
 *             轮廓，与 painterOutlineCacheKey 的 italic 位同一口径；
 *             位图路径并列为兜底，provider 样式差异不再共享条目）。
 *             像素尺寸经 scale（1/65536 量化）进入键；[2026-11-11]
 *             weight 也必须入键——真 Bold 文件槽按字重换字体文件，
 *             粗/常规仍是同一 face 却渲染两种字形，不入键即串味。
 *             键冲突概率可忽略；键生命周期限于单个 GPU 会话（图集随
 *             会话销毁），跨会话不比较。
 * @param      flags  painterGpuGlyphFlags 装配的内容维度位。
 * @param      weight 字重（并入哈希，隔离粗/常规字形）。
 */
static uint64_t painterGpuGlyphKey(const void* face, uint32_t codepoint,
                                   float scale, uint32_t flags,
                                   int weight)
{
    uint64_t hash = (uint64_t)(uintptr_t)face;
    uint32_t scaleKey;
    double scaled;
    if (!(scale > 0.0f) || !isfinite(scale))
        scaleKey = 0u;
    else
    {
        scaled = (double)scale * 65536.0;
        scaleKey = scaled >= 4294967294.0 ? 0xfffffffeu
                                          : (uint32_t)(scaled + 0.5);
    }
    hash ^= hash >> 33;
    hash *= 0xff51afd7ed558ccdULL;
    hash ^= hash >> 33;
    hash ^= (uint64_t)codepoint << 1;
    hash ^= (uint64_t)scaleKey * 0x9E3779B97F4A7C15ULL;
    /* flags 只占低 2 位，须经独立奇常量乘法扩散再收尾雪崩，否则与
       codepoint<<1 的低位混叠（旧 AA 用 XOR 翻转整键，两套键空间
       碰撞结构相同，flags 通道不能沿用该做法）。 */
    hash ^= (uint64_t)(flags + 1u) * 0xC2B2AE3D27D4EB4FULL;
    /* [字重进 GPU 图集键 2026-11-11] 原注释「weight 仅影响度量或换
       face…不单独入键」在「真 Bold 文件槽」引入后失效：同一 face 下
       weight≥Bold 走**另一个字体文件**，字形不同却共用一条图集条目 ⇒
       先画先赢 ⇒ 字重串味（现场实证同页同码点笔画粗细不一致）。
       对标 Qt 6.8：粗/常规是不同字体引擎 ⇒ 不同字形缓存。此处把字重
       并入哈希（独立奇常量通道，与 flags 同款做法）。 */
    hash ^= (uint64_t)(weight > 0 ? (uint32_t)weight : 0u) *
            0x9E3779B185EBCA87ULL;
    hash ^= hash >> 29;
    hash *= 0x9E3779B97F4A7C15ULL;
    hash ^= hash >> 32;
    return hash;
}

/** @brief 键 flags 装配：bit0=AA 灰度覆盖，bit1=合成斜体，
 *         bit2+ = 文本对比曲线的 dpr 分档（见键注）。 */
static uint32_t painterGpuGlyphFlags(bool antialias, bool italic,
                                     float stateDpr)
{
    /* bit2+ = 文本对比曲线的 dpr 分档（painterTextBoostBand，键=
       painter 状态 DPR，与 SW 侧取档同源）：GPU 侧把对比曲线**烘进
       图集覆盖**（GPU 侧无混合端可查表，见
       painterApplyTextContrastToCoverage 注）⇒ 档位变化时图集里的旧
       条目存的是旧档曲线，若不入键，换屏/改缩放后会沿用旧档浓淡。
       SW 侧在混合端实时查表（painterTextContrastLut 内按状态 DPR
       分档重建），天然跟随；GPU 侧必须靠键把档位显式带进去。 */
    return (antialias ? 1u : 0u) | (italic ? 2u : 0u) |
           ((uint32_t)painterTextBoostBand(stateDpr) << 2);
}

/** @brief GPU 字形覆盖是否施加文本对比曲线（XGPU_TEXT_CONTRAST，缺省开）。
 * @details 缺省开=与 SW 侧同口径；显式 "0" 回退到「GPU 用原始 FT 覆盖」
 *          （= 2026-11-01 之前的旧行为：GPU 文本比软件浅一档）。 */
static bool xpainter_gpu_text_contrast_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_TEXT_CONTRAST");
        requested = !(value && *value && value[0] == '0' && value[1] == 0);
    }
    return requested != 0;
}

/** @brief 把文本对比曲线就地施加到字形覆盖图（覆盖率→覆盖率映射）。
 * @details 口径根因（2026-11-01 板端实测）：SW 侧三条字形链路都经
 *          **文本对比曲线**（painterTextContrastLut：γ + 带内提升包络，
 *          dpr 分档）：轮廓字混合端直写分支（XPainter.c:11437）与
 *          fallback 分支（11633）、点阵字 AA 链（10045）。GPU 侧此前
 *          **上传原始 FT 覆盖**、不查该表 ⇒ 每个 AA 边缘像素系统性地
 *          浅一档（板端实测：SW↔GPU 文本像素差 29775px，边缘有效覆盖
 *          差 ~0.26；实测样例 SW 灰 67/108 vs GPU 灰 128/161）。
 *          本函数把 GPU 侧补齐到与 SW 同曲线；dpr 分档随键进图集
 *          （painterGpuGlyphFlags bit2+），档位变化即换键换条目。
 * @param alpha 覆盖图（就地改写）；可为 NULL。
 * @param width/height 覆盖图尺寸（像素）。
 * @param stateDpr 发起绘制的 painter 状态 DPR（LUT 分档键，与 SW 混合
 *                  端 painterGlyphAlphaBlend 的取档同源）。
 */
static void painterApplyTextContrastToCoverage(uint8_t* alpha,
                                                int width, int height,
                                                float stateDpr)
{
    const uint8_t* lut;
    size_t count;
    size_t i;
    if (!alpha || width <= 0 || height <= 0) return;
    if (!xpainter_gpu_text_contrast_requested()) return;
    lut = painterTextContrastLut(stateDpr);
    if (!lut) return;
    count = (size_t)width * (size_t)height;
    for (i = 0; i < count; ++i)
        alpha[i] = lut[alpha[i]];
}

/* ========== 图集查找备忘索引（XGPU_GLYPH_HASH；默认开，"0"=关回退线性） ==========
 * Q 路点名：glyphAtlasContains 每字形线性扫 O(条目数)（backend 侧
   xgpu_glyph_atlas_find，上限 XGPU_GLYPH_ATLAS_MAX_ENTRIES=8192；常规
   文本页数百条目 × 每字符 3 次扫——contains 1 次 + drawGlyphAlpha 内部
   2 次）。painter 侧正结果备忘：键 (backend, 图集代次, glyphKey, w, h)
   → 已在图集，跳过 contains 线性扫（drawGlyphAlpha 内部扫描不在本文件
   域）。
   【六波默认关→八波修复默认开的因果】六波键 (backend, glyphKey, w, h)
   不完备：交互拖动下备忘陈旧命中（图集中途重置后条目已失）触发
   drawGlyphAlpha 契约失败 → 整串回退软件，与已提交的 GPU 字形叠加出
   整窗横向碎片（capture 实证）。修复两条腿：
   1) 键补全内容维度——glyphKey 并入 flags（AA+斜体，见
      painterGpuGlyphKey 注），消除「同键不同内容」的污染源；
   2) 图集代次批量失效——后端 xgpu_glyph_atlas_alloc 溢出/纵向重打包
      时整体清条目但无对外回调口径，本文件域内以 painter 侧代次惰性
      等价实现：备忘槽登记代次，探测比对不符即按死槽弃用；任一
      「alpha==NULL 且 drawGlyphAlpha 契约失败」（= 条目缺失的实证）
      推进代次一次作废全表。每次图集重置整进程最多付一次失败往返，
      而非六波的逐字形失败风暴。
   安全性论证：
   - 备忘只缓存正结果；「负结果不缓存，失败重查与现状同价」；
   - 自愈保留：drawGlyphAlpha 失败时仍删本槽（死槽复用语义下等价于
     代次作废，双保险）；陈旧命中先于删除被代次比对拦下；
   - 后端指针参与键：会话重建换实例 → 旧键自然不命中；同址复用的
     空图集由首个契约失败推进代次兜底；
   - g_glyphMemoEpoch 32 位回绕需 2^32 次图集重置，进程生命周期内
     不可达。绘制固定单线程（文件既有口径），无锁。 */

/** @brief XGPU_GLYPH_HASH 环境开关（进程内缓存；严格 "0"=关回退线性
 *         扫，其余值/未设=启用备忘。默认开原因与键完备性见上块注）。 */
static bool xpainter_glyph_hash_requested(void)
{
    static int requested = -1;
    if (requested < 0)
    {
        const char* value = XSystem_environment("XGPU_GLYPH_HASH");
        requested = !(value && value[0] == '0' && value[1] == '\0');
    }
    return requested != 0;
}

/** @brief 备忘槽数（2 的幂，开放寻址掩码；1024 槽 ×24B≈24KB 静态）。
 *  2026-10-12 瘦身：4096→1024——单屏活跃字形（≤1000）远小于旧容量，
 *  开放寻址 4 倍覆盖仍近满命中；命中 miss 只损失一次图集查询。 */
#ifndef XPAINTER_GLYPH_MEMO_SLOTS
#define XPAINTER_GLYPH_MEMO_SLOTS 1024u
#endif

typedef struct PainterGlyphMemoSlot
{
    const void* m_backend;  /**< 后端实例（NULL=空槽）。 */
    uint64_t m_key;         /**< 图集键（painterGpuGlyphKey 产物，含 flags）。 */
    uint32_t m_widthHeight; /**< (width<<16)|height 联合比对。 */
    uint32_t m_epoch;       /**< 登记时的图集代次（与当前不符=死槽）。 */
} PainterGlyphMemoSlot;

static PainterGlyphMemoSlot g_glyphMemo[XPAINTER_GLYPH_MEMO_SLOTS];

/** @brief 图集代次（painter 侧观测计数）：后端图集重置/重打包无回调
           口径，代次只在拿到「条目缺失实证」时惰性推进（见
           xpainter_glyph_memo_invalidate_all），全部旧登记一并作废。 */
static uint32_t g_glyphMemoEpoch;

/** @brief 探测备忘槽：命中返回槽指针；未中返回 NULL 并经 outFree 给出
           首个可复用槽（真空槽或代次过期的死槽，插入点）。死槽不作
           探测终止——其后方同簇可能仍有本代次存活键；真空槽才终止
           （与既有删除留空洞口径一致，链断只损性能不损正确性）。
           探测簇上限 64 步，超限视为未中且不插入（病态聚集时退化为
           直查，正确性不变）。 */
static PainterGlyphMemoSlot* xpainterGlyphMemoFind(
    const void* backend, uint64_t key, int width, int height,
    PainterGlyphMemoSlot** outFree)
{
    uint64_t h = key ^ (uint64_t)(uintptr_t)backend;
    uint32_t mask = XPAINTER_GLYPH_MEMO_SLOTS - 1u;
    uint32_t widthHeight = ((uint32_t)width << 16) | (uint32_t)height;
    uint32_t i;
    uint32_t n;
    if (outFree) *outFree = NULL;
    i = (uint32_t)((h ^ (h >> 32))) & mask;
    for (n = 0; n < 64; ++n)
    {
        PainterGlyphMemoSlot* slot = &g_glyphMemo[i];
        if (!slot->m_backend)
        {
            if (outFree && !*outFree) *outFree = slot;
            return NULL;
        }
        if (slot->m_epoch != g_glyphMemoEpoch)
        {
            /* 死槽：登记早于当前代次，内容不可信；记为插入点后继续
               探测（存活键可能落在其后）。 */
            if (outFree && !*outFree) *outFree = slot;
        }
        else if (slot->m_key == key && slot->m_widthHeight == widthHeight &&
                 slot->m_backend == backend)
            return slot;
        i = (i + 1u) & mask;
    }
    return NULL;
}

/** @brief 备忘查询：真=键已确认在图集（调用方可跳过 contains 线性扫）。 */
static bool xpainter_glyph_memo_get(const void* backend, uint64_t key,
                                    int width, int height)
{
    if (!backend) return false;
    if (xpainterGlyphMemoFind(backend, key, width, height, NULL))
    {
        ++g_xpainterProf.m_atlasMemoHits;
        return true;
    }
    return false;
}

/** @brief 备忘登记（仅在 contains 确认命中后调用：只缓存正结果）。
 *         目标槽可为代次过期的死槽——原地覆写保持探测链连续。 */
static void xpainter_glyph_memo_put(const void* backend, uint64_t key,
                                    int width, int height)
{
    PainterGlyphMemoSlot* slot;
    PainterGlyphMemoSlot* hit =
        xpainterGlyphMemoFind(backend, key, width, height, &slot);
    if (hit || !slot) return;
    slot->m_backend = backend;
    slot->m_key = key;
    slot->m_widthHeight = ((uint32_t)width << 16) | (uint32_t)height;
    slot->m_epoch = g_glyphMemoEpoch;
}

/** @brief 备忘自愈删除（drawGlyphAlpha 对 alpha==NULL 返回 false 时）。 */
static void xpainter_glyph_memo_drop(const void* backend, uint64_t key,
                                     int width, int height)
{
    PainterGlyphMemoSlot* hit =
        xpainterGlyphMemoFind(backend, key, width, height, NULL);
    if (hit)
    {
        hit->m_backend = NULL;
        hit->m_key = 0;
    }
}

/** @brief 图集代次推进（批量失效）：任一「备忘确认在图集、提交时
           条目却缺失」（alpha==NULL 且 drawGlyphAlpha 契约失败）即
           实证图集发生过整体重置（8192 条目溢出/纵向重打包/
           resetGlyphAtlas/会话重建同址复用）——此时全表登记都不可信，
           推进代次一次作废，避免逐字形各付一次失败往返（六波交互
           碎片的失败风暴即此形态）。槽内容不清（惰性）：代次比对
           不符即按死槽弃用，无 memset 开销。误推进（失败实因驱动
           瞬断等）只损失备忘加速，不损像素正确性。 */
static void xpainter_glyph_memo_invalidate_all(void)
{
    ++g_glyphMemoEpoch;
}

/** @brief 把一个 CPU 点阵字形转换成 alpha 纹理并提交给 GPU。 */
static bool painterGpuDrawBitmapGlyph(XPainter* self, uint32_t codepoint,
                                      int x, int baselineY,
                                      uint32_t color, float scale,
                                      const PainterBitmapFontTable* table,
                                      const XFontGlyphDsc* dsc,
                                      const unsigned char* glyph)
{
    float originX;
    float originY;
    float glyphWidth;
    float glyphHeight;
    int left;
    int top;
    int width;
    int height;
    uint8_t* alpha;
    uint64_t glyphKey;
    int row;
    bool antialias;
    bool atlasCached;
    if (!self || !self->m_gpuActive || !self->m_gpuBackend || !table ||
        !dsc || !glyph || !(scale > 0.0f) || !isfinite(scale))
        return false;
    originX = (float)x + (float)dsc->ofs_x * scale;
    originY = painter8x16GlyphOriginY(baselineY, 0.0f, scale, table, dsc);
    glyphWidth = (float)dsc->box_w * scale;
    glyphHeight = (float)dsc->box_h * scale;
    left = painter8x16FloorInt(originX);
    top = painter8x16FloorInt(originY);
    width = painter8x16CeilInt(originX + glyphWidth) - left;
    height = painter8x16CeilInt(originY + glyphHeight) - top;
    if (width <= 0 || height <= 0) return true;
    if ((size_t)width > SIZE_MAX / (size_t)height) return false;
    /* 覆盖内容维度先于键判定：AA 与非 AA 覆盖图不同（AA 存的边缘半
       覆盖 0x1b 被非 AA 命中复用会导致 "disabling text antialiasing
       restores hard edge" 失败），斜体经 flags 并列兜底（见键注）。
       antialias 供下方光栅复用，口径与旧实现逐位一致。 */
#if XPAINTER_RENDERHINT_ON
    antialias = (table->m_bpp > 1 || fabsf(scale - 1.0f) > 0.0001f) &&
                painter8x16CanAntialias(self);
#else
    antialias = false;
#endif /* XPAINTER_RENDERHINT_ON */
    glyphKey = painterGpuGlyphKey(XFont_face(&self->m_state.m_font),
                                  codepoint, scale,
                                  painterGpuGlyphFlags(
                                      antialias,
                                      XFont_italic(&self->m_state.m_font),
                                      self->m_state.m_devicePixelRatio),
                                  XFont_weight(&self->m_state.m_font));
    /* 图集命中：覆盖图已在 GPU，跳过 CPU 采样（alpha 传 NULL）。 */
    alpha = NULL;
    if (xpainter_glyph_hash_requested() &&
        xpainter_glyph_memo_get(self->m_gpuBackend, glyphKey,
                                width, height))
    {
        /* 备忘命中：跳过 contains 线性扫（atlas 段不计）。 */
        atlasCached = true;
    }
    else
    {
        uint64_t profAtlasT0 = xpainter_prof_requested()
                                   ? xpainter_prof_now_ns() : 0;
        atlasCached = XGpuRenderBackend_glyphAtlasContains(
            self->m_gpuBackend, glyphKey, width, height);
        if (xpainter_prof_requested())
        {
            g_xpainterProf.m_atlasNs += xpainter_prof_now_ns() - profAtlasT0;
            ++g_xpainterProf.m_atlasCount;
        }
        if (atlasCached && xpainter_glyph_hash_requested())
            xpainter_glyph_memo_put(self->m_gpuBackend, glyphKey,
                                    width, height);
    }
    if (!atlasCached)
    {
        alpha = (uint8_t*)XMalloc_System((size_t)width * (size_t)height);
        if (!alpha) return false;
        /* antialias 已在键计算前判定（上方），口径不变。 */
        for (row = 0; row < height; ++row)
        {
            int column;
            for (column = 0; column < width; ++column)
            {
                float coverage;
                if (antialias)
                    coverage = painter8x16GlyphCoverage(
                        glyph, table, (float)(left + column) - originX,
                        (float)(top + row) - originY, scale);
                else
                {
                    int sourceX = (int)floorf(
                        ((float)(left + column) - originX) / scale);
                    int sourceY = (int)floorf(
                        ((float)(top + row) - originY) / scale);
                    int value = painter8x16MaskValue(glyph, table, sourceX, sourceY);
                    int threshold = table->m_bpp > 1
                        ? (1 << (table->m_bpp - 1)) : 1;
                    coverage = value >= threshold ? 1.0f : 0.0f;
                }
                if (coverage <= 0.0f) alpha[row * width + column] = 0u;
                else if (coverage >= 1.0f) alpha[row * width + column] = 255u;
                else alpha[row * width + column] = (uint8_t)(coverage * 255.0f + 0.5f);
            }
        }
        /* 文本对比曲线（与 SW 点阵 AA 链同曲线，10045 行同款口径）——
           见 painterApplyTextContrastToCoverage 注。 */
        painterApplyTextContrastToCoverage(alpha, width, height,
                                           self->m_state.m_devicePixelRatio);
    }
    if (!XGpuRenderBackend_drawGlyphAlpha(
            self->m_gpuBackend, glyphKey,
            width, height, alpha, width, left, top,
            color, self->m_state.m_opacity,
            self->m_state.m_compositionMode == XPainterCompositionMode_SourceOver))
    {
        /* 备忘自愈 + 图集代次批量失效：alpha==NULL 时本调用按契约失败
           = 条目缺失（图集已被重置/重打包/会话重建）——推进 painter 侧
           图集代次作废全部备忘正结果（否则六波形态的逐字形失败风暴
           会在一次图集重置后拖垮整帧文本），再删本槽兜底。 */
        if (!alpha)
            xpainter_glyph_memo_invalidate_all();
        xpainter_glyph_memo_drop(self->m_gpuBackend, glyphKey,
                                 width, height);
        if (alpha) XFree_System(alpha);
        return false;
    }
    if (alpha) XFree_System(alpha);
    return true;
}

/** @brief GPU 文本快速路径；变换、复杂合成和不可用字体回落软件。 */
static bool painterGpuDrawText(XPainter* self, int x, int baselineY,
                               const char* utf8, uint32_t color)
{
    PainterBitmapFontTable table;
    float scale;
    const char* p;
    if (!self || !self->m_gpuActive || !self->m_gpuBackend || !utf8)
        return false;
    /* 支持单位或纯平移（子控件经 translate 定位）；其它变换回退软件。 */
    if (!painterGpuTextDevicePoint(self, x, baselineY, &x, &baselineY))
        return false;
    painterGpuBatchFlush(); /* 批量：待定批先回 FBO，再设字形裁剪。 */
    if (!painterGpuApplyStateClip(self))
        return false;
    if (self->m_state.m_compositionMode != XPainterCompositionMode_Source &&
        self->m_state.m_compositionMode != XPainterCompositionMode_SourceOver)
        return false;
    table = painterBitmapFont(&self->m_state.m_font);
    scale = painterBitmapScaleForTable(&self->m_state.m_font, &table);
    if (!(scale > 0.0f) || !isfinite(scale)) return false;
#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
    if (table.m_bpp == 0)
    {
        /* outline 字形：与软件路径同一轮廓数据，CPU 光栅为 alpha 覆盖
           后经 drawAlphaBitmap 上传（对齐位图字形的 GPU 通道）。 */
        const char* q = utf8;
        while (*q != '\0')
        {
            uint32_t cp;
            XFontOutlineGlyphMetrics metrics;
            int advance;
            if (*q == '\n') break;
            cp = painter8x16DecodeNext(&q);
            if (cp < 0x20u)
            {
                x += painter8x16Metric(table.m_width, scale);
                continue;
            }
            XMemset(&metrics, 0, sizeof(metrics));
            /* [缺字不弃行 2026-10-31] 与 painterDrawCodepoint 的 GPU 分支
             * 同口径：字形构建不出来（点阵字库无该码点且轮廓面不可用）
             * 时按空字形跳过、advance 照推——**绝不 return false 弃整行**。
             * 实测：输出区一行「create_gbk: gbk娴嫭瘟」在 U+5A34 后截断，
             * 整行剩余字形全部丢失（GPU 路径对单个缺字 return false，
             * 行内后继字形不再绘制）——这就是用户看到的「显示不全」。 */
            if (!painterOutlineGlyphBuildable(&self->m_state.m_font, cp,
                                              scale))
            {
                x += painterOutlineGlyphAdvance(&self->m_state.m_font, cp,
                                                &table, scale);
                continue;
            }
            if (!painterGpuDrawOutlineGlyph(self, x, baselineY, cp, color,
                                            scale, &metrics))
                return false;
            advance = metrics.advance > 0
                          ? painter8x16Metric(metrics.advance, scale)
                          : painterOutlineGlyphAdvance(&self->m_state.m_font,
                                                       cp, &table, scale);
            x += advance;
        }
        return true;
    }
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */
    if (table.m_bpp <= 0) return false;
    p = utf8;
    while (*p != '\0')
    {
        uint32_t cp;
        unsigned char glyphData[XFONT_BITMAP_MAX_HEIGHT *
                                XFONT_BITMAP_MAX_ROW_BYTES];
        PainterBitmapFontTable glyphTable = table;
        XFontGlyphDsc dsc;
        uint64_t glyphLoadT0;
        bool glyphLoaded;
        if (*p == '\n') break;
        cp = painter8x16DecodeNext(&p);
        if (cp < 0x20u)
        {
            x += painter8x16Metric(table.m_width, scale);
            continue;
        }
        glyphLoadT0 = xpainter_prof_requested()
                          ? xpainter_prof_now_ns() : 0;
        glyphLoaded = painterLoadGlyph(&self->m_state.m_font, cp,
                                       &glyphTable, &dsc, glyphData,
                                       sizeof(glyphData));
        if (xpainter_prof_requested())
        {
            /* glyphLoad 段：图集命中时位图拷贝+faceInfo 查询为纯浪费
               （dsc 元数据 advance/ofs 仍必需）。 */
            g_xpainterProf.m_glyphLoadNs +=
                xpainter_prof_now_ns() - glyphLoadT0;
            ++g_xpainterProf.m_glyphLoadCount;
        }
        if (!glyphLoaded)
            continue;
#if XPAINTER_BACKGROUND_ON && XPAINTER_BRUSH_ON
        if (self->m_state.m_backgroundMode == XPainterBackgroundMode_Opaque &&
            self->m_state.m_backgroundBrush.m_style != XPainterBrushStyle_NoBrush)
        {
            XRect backgroundRect;
            backgroundRect.x = x;
            backgroundRect.y = baselineY - painter8x16Metric(
                (int)dsc.box_h + (int)dsc.ofs_y, scale);
            backgroundRect.width = painter8x16Metric(dsc.box_w, scale);
            backgroundRect.height = painter8x16Metric(dsc.box_h, scale);
            if (!XPainter_fillRect(self, &backgroundRect,
                                   self->m_state.m_backgroundBrush.m_color))
                return false;
        }
#endif /* XPAINTER_BACKGROUND_ON && XPAINTER_BRUSH_ON */
        if (!painterGpuDrawBitmapGlyph(self, cp, x, baselineY, color, scale,
                                       &glyphTable, &dsc, glyphData))
            return false;
        x += painter8x16GlyphAdvance(&dsc, &table, scale);
    }
    return true;
}
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */

/* ---------- capitalization 同源变换（FONT-CAP 2026-12-10） ---------- */
/* [Qt 取证] 本机源码 /home/xinyue/Qt-src/6.8.3/Src/qtbase/src/gui/text/，
 * 行号为现场实际读到的原文：
 *  - qtextengine.cpp:45-52 Itemizer::generate(start,length,caps)：按 caps
 *    分派——SmallCaps→generateScriptItemsSmallCaps、Capitalize→
 *    generateScriptItemsCapitalize、其余非 MixedCase→
 *    generateScriptItemsAndChangeCase(Lowercase|Uppercase)、MixedCase→
 *    普通切分（零大小写变化）。原文关键句：`if (caps == QFont::SmallCaps)
 *    generateScriptItemsSmallCaps(...) else if (caps == QFont::Capitalize)
 *    generateScriptItemsCapitalize(...) else if (caps != QFont::MixedCase)
 *    generateScriptItemsAndChangeCase(...)`。
 *  - qtextengine.cpp:1369-1390 整形阶段对带大小写旗标的 item 逐码点做
 *    **简单**大小写映射：`si.analysis.flags == QScriptAnalysis::Lowercase ?
 *    QChar::toLower(ucs4) : QChar::toUpper(ucs4)`（代理对成对处理）。
 *  - qfont.cpp:260-269 QFontPrivate::alterCharForCapitalization：
 *    `case QFont::AllUppercase: case QFont::SmallCaps: c = c.toUpper();
 *    break; case QFont::AllLowercase: c = c.toLower(); break;`。
 *  - qfont.cpp:271-284 smallCapsFontPrivate()：SmallCaps 的字形缩小在
 *    **渲染层**——同字体 `font.setPointSizeF(pointSize * .7)`（像素口径
 *    `(pixelSize * 7 + 5) / 10`）；qtextengine.cpp:2378-2380 整形时对
 *    SmallCaps item 取该小号引擎。
 *  - qtextengine.cpp:140-164 generateScriptItemsSmallCaps：**只做切分 +
 *    打标记**，原文关键句：`// split text into parts that are already
 *    uppercase and parts that are lowercase, and mark the latter to be
 *    uppercased later.`——小写段打 QScriptAnalysis::SmallCaps，大写段原样。
 *  - qtextengine.cpp:82-116 generateScriptItemsCapitalize：按
 *    QTextBoundaryFinder::Word 词边界（qtextboundaryfinder.cpp:18 →
 *    QUnicodeTools::WordBreaks，UAX #29）给**每个词首** item 打 Uppercase
 *    旗标，其余字符旗标不变 ⇒ Qt 的 Capitalize = 每词首字母大写、其余
 *    **保持原样**（不强制小写）。任务书「首字母大写其余小写」系转抄短语，
 *    以现场读到的原文为准。
 *  - qfontmetrics.cpp:381/437：度量侧（xHeight/leftBearing）同样按
 *    capitalization 取小号字体/改字符 ⇒ **度量与绘制必须同源**，本助手
 *    被 XPainter_drawText / XPainter_textWidth / XPainter_textWidthRange
 *    三入口共用（GPU 快速路径 painterGpuDrawText 在 impl 内部拿到的已是
 *    变换后文本，天然一致）。
 *
 * [落地口径]
 *  - 映射范围：ASCII + Latin-1（含 ÿ(U+00FF)↔Ÿ(U+0178)）；表外码点
 *    （Cyrillic/Greek/CJK 等）**原样通过**，在此登记为有界差异——Qt 用
 *    全 Unicode 简单映射表（QChar::toUpper/toLower），X 无该表。
 *  - SmallCaps：按「小写字母→大写形态」处理（对齐 generateScriptItems-
 *    SmallCaps 的语义方向）；**字形缩到 0.7 倍这一步 X 不做**（X 的度量/
 *    字形链无「同字体小号字形」通道）⇒ SmallCaps 宽度/字形与 Qt 有
 *    **有界差异**，登记于此，不硬造小号字形。
 *  - Capitalize 词首近似 = 本码点是有大小写映射的字母 且 (串首 ∨ 上一
 *    码点不是字母/数字)——对齐 UAX #29 WB9/WB10（字母×数字、数字×字母
 *    不断词）；「'」等 MidLetter 连字（如 don't 的 't'）会误判词首，
 *    登记为有界差异（Qt 有完整 UAX #29 词边界表，X 无）。
 *  - 等长不变量：映射表内每对映射的 UTF-8 字节长相等（ASCII 1→1、
 *    Latin-1 字母 2→2、ÿ↔Ÿ 2→2），无效序列原字节照抄（解码器口径：
 *    返回 0xFFFD 但只前进 1 字节，不重编 3 字节替换符）⇒ 变换前后
 *    **字节结构与码点边界完全一致**，XPainter_textWidthRange 的字节
 *    区间语义因此可原样沿用（防御核对见其包装层）。
 *  - 双重应用幂等：GPU 软件局部提交（painterGpuDrawTextCommand）与
 *    XPicture 回放会对同一文本再过一遍本入口，四种模式均幂等
 *    （大写/小写/小型大写已达标字符映射为自身；Capitalize 词首已大写
 *    字符再映射仍为自身）。 */

/** @brief 简单大写映射（ASCII + Latin-1 子集；表外原样）。 */
static uint32_t painterCapToUpper(uint32_t cp)
{
    if (cp >= 0x61u && cp <= 0x7Au) return cp - 0x20u;       /* a-z */
    if (cp >= 0x00E0u && cp <= 0x00FEu && cp != 0x00F7u)     /* à-þ 除 ÷ */
        return cp - 0x20u;
    if (cp == 0x00FFu) return 0x0178u;                       /* ÿ → Ÿ */
    return cp;
}

/** @brief 简单小写映射（ASCII + Latin-1 子集；表外原样）。 */
static uint32_t painterCapToLower(uint32_t cp)
{
    if (cp >= 0x41u && cp <= 0x5Au) return cp + 0x20u;       /* A-Z */
    if (cp >= 0x00C0u && cp <= 0x00DEu && cp != 0x00D7u)     /* À-Þ 除 × */
        return cp + 0x20u;
    if (cp == 0x0178u) return 0x00FFu;                       /* Ÿ → ÿ */
    return cp;
}

/** @brief 判断码点是否为「有大小写映射的字母」（Capitalize 词首判定用）。 */
static bool painterCapIsCasedLetter(uint32_t cp)
{
    return (cp >= 0x41u && cp <= 0x5Au) || (cp >= 0x61u && cp <= 0x7Au) ||
           (cp >= 0x00C0u && cp <= 0x00FFu &&
            cp != 0x00D7u && cp != 0x00F7u);
}

/** @brief 判断码点是否与字母连词（UAX #29 WB9/WB10：字母×数字不断词）。 */
static bool painterCapIsWordJoiner(uint32_t cp)
{
    return painterCapIsCasedLetter(cp) || (cp >= 0x30u && cp <= 0x39u);
}

/** @brief 码点的 UTF-8 编码字节长（映射对全部落在 1/2 字节档）。 */
static int painterCapUtf8EncodedLen(uint32_t cp)
{
    if (cp < 0x80u) return 1;
    if (cp < 0x800u) return 2;
    if (cp < 0x10000u) return 3;
    return 4;
}

/** @brief 码点的 UTF-8 编码（完整四档；本模块映射实际只产 1/2 字节档）。 */
static int painterCapUtf8Encode(uint32_t cp, char* out)
{
    if (cp < 0x80u)
    {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800u)
    {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u)
    {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    out[0] = (char)(0xF0u | (cp >> 18));
    out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4;
}

/** @brief 按大小写模式映射单码点（词边界在**原文**上判定——Qt 同款：
 *         itemize 先于大小写，generateScriptItemsCapitalize 分析的是
 *         原串 m_string，见 qtextengine.cpp:82-116）。 */
static uint32_t painterCapMapCodepoint(int cap, uint32_t cp,
                                       bool atStringStart, uint32_t prevCp)
{
    switch (cap)
    {
    case XFont_AllUppercase:
    case XFont_SmallCaps:
        /* qfont.cpp:260-269 原文：AllUppercase 与 SmallCases 同走
           c.toUpper()（SmallCaps 的缩小在渲染层，X 不做，见块注）。 */
        return painterCapToUpper(cp);
    case XFont_AllLowercase:
        return painterCapToLower(cp);
    case XFont_Capitalize:
        if (!painterCapIsCasedLetter(cp)) return cp;
        if (atStringStart) return painterCapToUpper(cp);
        if (painterCapIsWordJoiner(prevCp)) return cp;
        return painterCapToUpper(cp);
    default:
        return cp; /* MixedCase 与野值：零变化。 */
    }
}

/** @brief capitalization 同源变换助手——绘制与度量共用的唯一入口。
 *  @param font     字体属性对象（读 XFont_capitalization；可 NULL）。
 *  @param utf8     输入 UTF-8 文本（NUL 结尾；可 NULL）。
 *  @param stackBuf 调用方栈缓冲（建议 256 字节）。
 *  @param stackCap 栈缓冲容量（字节）。
 *  @param heapBuf  出参：文本超长时指向 XMalloc_System 分配的堆缓冲，
 *                  调用方用完 XFree_System 释放；可 NULL（此时超长文本
 *                  放弃变换按原文返回，不丢不崩）。
 *  @param outLen   出参：变换后字节长（不含 NUL；可 NULL）。
 *  @return 变换后文本指针（NUL 结尾）。MixedCase/野值/表外零变化文本/
 *          分配失败时**原样返回 utf8**——零拷贝、零行为变化（回归护栏）。
 *  @note 循环内零分配：超长文本只在整个变换开始前做一次堆分配。 */
static const char* painterApplyCapitalization(const XFont* font,
                                              const char* utf8,
                                              char* stackBuf,
                                              size_t stackCap,
                                              char** heapBuf,
                                              size_t* outLen)
{
    int cap;
    const char* p;
    char* buf;
    size_t need;
    uint32_t prevCp;
    bool atStart;
    bool changed;
    if (heapBuf) *heapBuf = NULL;
    if (outLen) *outLen = 0u;
    if (!font || !utf8 || !stackBuf || stackCap == 0u) return utf8;
    cap = XFont_capitalization(font);
    if (cap != XFont_AllUppercase && cap != XFont_AllLowercase &&
        cap != XFont_SmallCaps && cap != XFont_Capitalize)
        return utf8; /* MixedCase 缺省与野值：Qt 口径零大小写变化。 */
    /* 第一遍：累计变换后字节长并探测是否有实际变化。 */
    need = 0u;
    changed = false;
    atStart = true;
    prevCp = 0u;
    p = utf8;
    while (*p != '\0')
    {
        const char* cpStart = p;
        uint32_t cp = painter8x16DecodeNext(&p);
        uint32_t mapped = painterCapMapCodepoint(cap, cp, atStart, prevCp);
        if (mapped != cp)
        {
            need += (size_t)painterCapUtf8EncodedLen(mapped);
            changed = true;
        }
        else
        {
            need += (size_t)(p - cpStart); /* 原字节照抄（含无效序列）。 */
        }
        prevCp = cp;
        atStart = false;
    }
    if (!changed) return utf8; /* 数字/符号/已达标文本：零拷贝。 */
    buf = (need + 1u <= stackCap) ? stackBuf
                                  : (char*)XMalloc_System(need + 1u);
    if (!buf) return utf8; /* 分配失败：按未变换处理，两侧仍同源。 */
    /* 第二遍：落变换结果（内层循环零分配）。 */
    {
        char* w = buf;
        p = utf8;
        atStart = true;
        prevCp = 0u;
        while (*p != '\0')
        {
            const char* cpStart = p;
            uint32_t cp = painter8x16DecodeNext(&p);
            uint32_t mapped =
                painterCapMapCodepoint(cap, cp, atStart, prevCp);
            if (mapped != cp)
            {
                w += painterCapUtf8Encode(mapped, w);
            }
            else
            {
                size_t raw = (size_t)(p - cpStart);
                XMemcpy(w, cpStart, raw);
                w += raw;
            }
            prevCp = cp;
            atStart = false;
        }
        *w = '\0';
    }
    if (buf != stackBuf)
    {
        if (heapBuf)
        {
            *heapBuf = buf;
        }
        else
        {
            XFree_System(buf);
            return utf8; /* 调用方不收堆：放弃变换，不交悬空指针。 */
        }
    }
    if (outLen) *outLen = need;
    return buf;
}

/* ---------- 公开文本 API（字体由 XFont 选择，无字库专用命名） ---------- */

/* capitalization 在此入口消费（FONT-CAP）：先过同源变换助手再进原实现
   ——GPU 快速路径 / XPicture 录制 / 软件光栅循环拿到的都是变换后文本。 */
static bool painterDrawTextImpl(XPainter* self, int x, int baselineY,
                                const char* utf8, uint32_t color);
static int painterTextWidthImpl(const XFont* font, const char* utf8);
static int painterTextWidthRangeImpl(const XFont* font, const char* utf8,
                                     int startByte, int endByte);

static bool painterDrawTextImpl(XPainter* self, int x, int baselineY,
                                const char* utf8, uint32_t color)
{
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    if (self && self->m_gpuActive)
    {
        /* text 段（总口径）：GPU 文本分支全程，内含 clip/flush/glyphLoad/
           atlas 子段，求和不互斥。 */
        uint64_t profT0 = xpainter_prof_requested()
                              ? xpainter_prof_now_ns() : 0;
        /* 下划线/删除线/上划线：GPU 文本快速路径（painterGpuDrawText）
           只画字形、不渲染装饰线（对称于 QFont 语义）；带装饰的文本
           一律走软件光栅局部提交——软件循环按字体标志补画三线
           （painterDrawStrikeOverline），保证三后端一致（Phase 3.2 GPU
           回归 [C1-FAIL] QSS 下划线修复）。 */
        bool hasDecoration = XFont_underline(&self->m_state.m_font) ||
                             XFont_strikeOut(&self->m_state.m_font) ||
                             XFont_overline(&self->m_state.m_font);
        /* [字距闭合] GPU 快路径不施加 letterSpacing/wordSpacing；带字距
         * 的字体同样改走软件局部提交，保证与度量口径一致。 */
        hasDecoration = hasDecoration ||
                        self->m_state.m_font.m_letterSpacing ||
                        self->m_state.m_font.m_wordSpacing;
        if (!hasDecoration &&
            painterGpuDrawText(self, x, baselineY, utf8, color))
        {
            if (xpainter_prof_requested())
            {
                g_xpainterProf.m_textNs += xpainter_prof_now_ns() - profT0;
                ++g_xpainterProf.m_textCount;
            }
            return true;
        }
        /* GPU 文本快速路径不支持的形态（复杂变换/多矩形裁剪/
           字体装饰）：软件光栅局部提交。 */
        {
            PainterGpuTextArgs args;
            bool textOk;
            args.m_x = x;
            args.m_baselineY = baselineY;
            args.m_utf8 = utf8;
            args.m_color = color;
            textOk = painterGpuSubmitSoftwareCommand(
                self, painterGpuDrawTextCommand, &args);
            if (xpainter_prof_requested())
            {
                g_xpainterProf.m_textNs += xpainter_prof_now_ns() - profT0;
                ++g_xpainterProf.m_textCount;
            }
            return textOk;
        }
    }
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
    XPAINTER_GPU_FALLBACK(self);
    PainterBitmapFontTable table;
    float scale;
    void* reusableOutlinePath = NULL;
    bool outlinePathInitialized = false;
#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
    XPainterPath outlinePathStorage;
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */
    if (!self || self->m_deviceKind == XPainterDevice_None)
        return false;
    if (!utf8 || utf8[0] == '\0')
        return true; /* 空文本视为无操作成功 */
    /* QPicturePaintEngine writes one text command rather than exposing the
       glyph rasterization as implementation-detail rectangles.  During
       replay m_replaying suppresses this branch, so the same command is
       rendered exactly once on the destination painter. */
    if (self->m_deviceKind == XPainterDevice_Picture && self->m_picture &&
        !self->m_replaying)
        return XPicture_recordDrawText(self->m_picture, x, baselineY,
                                       utf8, color, &self->m_state.m_font);
    table = painterBitmapFont(&self->m_state.m_font);
    scale = painterBitmapScaleForTable(&self->m_state.m_font, &table);
#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
    if (table.m_bpp == 0)
    {
        XPainterPath_init(&outlinePathStorage);
        reusableOutlinePath = &outlinePathStorage;
        outlinePathInitialized = true;
    }
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */
    {
        const char* p = utf8;
        while (*p != '\0')
        {
            uint32_t cp;
            if (*p == '\n')
                break; /* 单行绘制：换行符前停止 */
            cp = painter8x16DecodeNext(&p);
            if (cp < 0x20u)
            {
                x += painter8x16Metric(table.m_width, scale); /* 控制字符：占位不画 */
                continue;
            }
#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
            if (table.m_bpp == 0)
            {
                int xBefore = x;
                XFontOutlineGlyphMetrics metrics;
                bool drawn;
                XMemset(&metrics, 0, sizeof(metrics));
                drawn = painterDrawOutlineGlyph(self, x, baselineY, cp, color,
                                                scale, &metrics,
                                                outlinePathInitialized
                                                    ? reusableOutlinePath : NULL);
                if (drawn && metrics.advance > 0)
                    x += painter8x16Metric(metrics.advance, scale);
                else
                    x += painterOutlineGlyphAdvance(&self->m_state.m_font, cp,
                                                    &table, scale);
                x += painterFontExtraAdvance(&self->m_state.m_font,
                                             x - xBefore, cp); /* 字距。 */
                /* [装饰修复] 软件循环按字体标志补画删除线/上划线
                 *（下划线在 painterDrawCodepoint 内），此前 GPU/软件两路
                 * 经 drawText 时三线均被静默丢弃。 */
                painterDrawStrikeOverline(self, xBefore, x - xBefore,
                                          baselineY, color, &table, scale);
                continue;
            }
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */
            {
                unsigned char glyphData[XFONT_BITMAP_MAX_HEIGHT *
                                         XFONT_BITMAP_MAX_ROW_BYTES];
                XFontGlyphDsc dsc;
                PainterBitmapFontTable glyphTable = table;
                if (!painterLoadGlyph(&self->m_state.m_font, cp, &glyphTable,
                                      &dsc, glyphData, sizeof(glyphData)))
                    continue;
                painter8x16DrawGlyphScaled(self, x, baselineY, color,
                                           glyphData, scale, &glyphTable, &dsc);
                {
                    int xBefore = x;
                    x += painter8x16GlyphAdvance(&dsc, &table, scale);
                    x += painterFontExtraAdvance(&self->m_state.m_font,
                                                 x - xBefore, cp); /* 字距。 */
                    painterDrawStrikeOverline(self, xBefore, x - xBefore,
                                              baselineY, color, &table,
                                              scale);
                }
            }
            if (cp < 0x20u) continue;
        }
    }
#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
    if (outlinePathInitialized)
        XPainterPath_deinit(&outlinePathStorage);
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */
    return true;
}

bool XPainter_drawText(XPainter* self, int x, int baselineY,
                       const char* utf8, uint32_t color)
{
    char capBuf[256];
    char* capHeap = NULL;
    const char* text;
    bool ok;
    /* [FONT-CAP] 同源变换（见 painterApplyCapitalization 块注）：GPU 快速
       路径与 XPicture 录制收到的都是变换后文本；栈上 256 字节、超长一次性
       堆分配，函数退出即释放（GPU 软件局部提交 drawCommand 同步重入，
       文本仅重入期间借用，退出后无引用；XPicture_recordDrawText 已把
       文本拷进指令载荷，XPicture.c:1010 XMemcpy(payload+..., utf8, ...)）。 */
    text = painterApplyCapitalization(self ? &self->m_state.m_font : NULL,
                                      utf8, capBuf, sizeof(capBuf),
                                      &capHeap, NULL);
    ok = painterDrawTextImpl(self, x, baselineY, text, color);
    if (capHeap) XFree_System(capHeap);
    return ok;
}

int XPainter_textWidth(const XFont* font, const char* utf8)
{
    char capBuf[256];
    char* capHeap = NULL;
    const char* text;
    int width;
    /* [FONT-CAP] 与绘制同源：AllUppercase 下 'a'..'z' 的度量走 'A'..'Z'
       字形（Qt 度量侧同款消费，qfontmetrics.cpp:437 leftBearing 用
       alterCharForCapitalization 改字符后取步进）。 */
    text = painterApplyCapitalization(font, utf8, capBuf, sizeof(capBuf),
                                      &capHeap, NULL);
    width = painterTextWidthImpl(font, text);
    if (capHeap) XFree_System(capHeap);
    return width;
}

/** @brief textWidth 原实现（capitalization 同源变换之后调用的度量主体）。 */
static int painterTextWidthImpl(const XFont* font, const char* utf8)
{
    PainterBitmapFontTable table = painterBitmapFont(font);
    const char* p;
    float scale;
    int width = 0;
    if (!utf8)
        return 0;
    scale = painterBitmapScaleForTable(font, &table);
    p = utf8;
    while (*p != '\0' && *p != '\n')
    {
        uint32_t cp = painter8x16DecodeNext(&p);
        width += painterCodepointAdvance(font, &table, scale, cp);
    }
    return width;
}

/** @brief 轮廓 face 的代表字形采样最大步进（FT 家族槽不可用时的回退通道）。
 *  @details 口径 = 既有 XHeaderView 采样集（ASCII 可见字符 + 全角/宽字形
 *           样本）；仅用于静态 provider 轮廓 face（无 FT 家族槽，取不到
 *           hhea 的 advanceWidthMax）。**不能**冒充 QFontMetrics::maxWidth：
 *           捆绑缺省字体里 hhea 上界是 3em 而所有 Unicode 码点最多 1em
 *           （见 XPainter_maxCharAdvance 头注），采样永远取不到真值。
 *  @param font  字体属性对象。
 *  @param table 度量表（painterBitmapFont 结果）。
 *  @param scale 当前缩放因子。
 *  @return 采集中最大单字步进（像素；无字形 0）。 */
static int painterSampledMaxAdvance(const XFont* font,
                                    const PainterBitmapFontTable* table,
                                    float scale)
{
    static const char* const kWideSamples[] = {
        "W", "M", "@",
        "\xE6\xB1\x89",   /* 汉（全角） */
        "\xE5\x9B\xBD",   /* 国 */
        "\xE9\xBB\x8C",   /* 黌 */
        "\xE2\x88\x9A",   /* √ */
        "\xE2\x80\xA6",   /* … */
        NULL
    };
    int best = 0;
    int ch;
    int i;
    for (ch = 33; ch <= 126; ++ch)
    {
        int w = painterCodepointAdvance(font, table, scale, (uint32_t)ch);
        if (w > best) best = w;
    }
    for (i = 0; kWideSamples[i] != NULL; ++i)
    {
        const char* p = kWideSamples[i];
        uint32_t cp = painter8x16DecodeNext(&p);
        int w = painterCodepointAdvance(font, table, scale, cp);
        if (w > best) best = w;
    }
    return best;
}

int XPainter_maxCharAdvance(const XFont* font)
{
    PainterBitmapFontTable table = painterBitmapFont(font);
    float scale = painterBitmapScaleForTable(font, &table);
    int px = painterTargetPixelSize(font, &table);
    if (table.m_bpp != 0)
    {
        /* 点阵 face：等宽单元格宽（位图引擎的 maxCharWidth 同口径：字库
           无更宽字形，逐字形解码的步进上限就是单元格宽）。 */
        return painter8x16Metric(table.m_width, scale);
    }
#if XFONT_FT_ON && XFONT_OUTLINE_ON && XPAINTER_PATH_ON
    {
        /* FT 家族槽真值（Qt maxWidth 的引擎来源）：XFontFt.h
           XFontFt_fileMaxAdvance 头注列了实测口径（捆绑字体 3em / 12px
           ⇒ 36px、32px ⇒ 96px）与「采样必然取不到」的证据。字号用本模块
           唯一换算点 painterTargetPixelSize（XCore 不反查 XGui）。 */
        int ftPx = 0;
        if (px > 0 && XFontFt_fileMaxAdvance(font, px, &ftPx) && ftPx > 0)
            return ftPx;
    }
#endif /* XFONT_FT_ON && XFONT_OUTLINE_ON && XPAINTER_PATH_ON */
    /* 无 FT 家族槽（静态 provider 轮廓 face / FT 关闭档）：采样回退。 */
    return painterSampledMaxAdvance(font, &table, scale);
}

int XPainter_textHeight(const XFont* font)
{
    PainterBitmapFontTable table = painterBitmapFont(font);
    return painter8x16Metric(table.m_height,
                             painterBitmapScaleForTable(font, &table));
}

int XPainter_textAscent(const XFont* font)
{
    PainterBitmapFontTable table = painterBitmapFont(font);
    return painter8x16Metric(table.m_ascent,
                             painterBitmapScaleForTable(font, &table));
}

int XPainter_textDescent(const XFont* font)
{
    PainterBitmapFontTable table = painterBitmapFont(font);
    return painter8x16Metric(table.m_descent,
                             painterBitmapScaleForTable(font, &table));
}

/** @brief 基线到字形可视顶部的距离（outline 用字形盒，点阵回退 ascent）。 */
int XPainter_textGlyphAscent(const XFont* font)
{
    PainterBitmapFontTable table = painterBitmapFont(font);
    float scale = painterBitmapScaleForTable(font, &table);
    if (table.m_bpp == 0) {
        /* outline 表：查询代表字形（'A'）的盒参数，与绘制定位公式
           （baselineY - (box_h + ofs_y)*scale）同源。P2.5 换点（§8）：
           scale 在手且绘制定位在 FT 档用 hinted 几何，盒查询须经新槽
           与绘制同源（无字号载体的 face 默认实现转发旧槽）。 */
        const XFontFace* face = XFont_face(font);
        XFontOutlineGlyphMetrics metrics;
        XMemset(&metrics, 0, sizeof(metrics));
        if (face &&
            XFontFace_loadOutlineGlyphScaled_base(face, font, scale,
                                                  (uint32_t)'A', &metrics,
                                                  NULL)) {
            int top = metrics.yMax;
            return top > 0 ? painter8x16Edge(top, scale) : 0;
        }
    }
    return painter8x16Metric(table.m_ascent, scale);
}

int XPainter_drawGlyph(XPainter* self, int x, int baselineY,
                       const char* utf8, uint32_t color)
{
    PainterBitmapFontTable table;
    float scale;
    const char* p;
    const char* start;
    uint32_t cp;
    int adv;
    bool drawable;
    if (!utf8 || utf8[0] == '\0')
        return 0;
    start = utf8;
    p = utf8;
    cp = painter8x16DecodeNext(&p);
    adv = (int)(p - start);
    if (cp < 0x20u)
        return adv; /* 控制字符：占位不画 */
    drawable = (self != NULL) && (self->m_deviceKind != XPainterDevice_None);
    if (!drawable)
        return adv;
    table = painterBitmapFont(&self->m_state.m_font);
    scale = painterBitmapScaleForTable(&self->m_state.m_font, &table);
#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
    if (table.m_bpp == 0)
    {
        /* [缺字跳过 2026-10-31 · drawGlyph 补口] 与 painterDrawCodepoint
         * GPU 分支同口径：字形构建不出来（点阵字库无该码点且轮廓面不可
         * 用）时**直接跳过、绝不 painterGpuFallback 整帧降级**。
         * drawGlyph 是文本控制器（XLabel 富文本/XTextControl 族）的
         * 逐字形路径——输出区整段测试日志含 GBK 产物字符（娴嫭瘟等
         * 点阵字库没有的码点），每帧每个缺字都触发一次整帧降级 →
         * 帧呈现停摆，屏幕冻结在缺字出现前的旧帧（实测「显示不全」：
         * 标签模型里 8028 字符/hint 4304px 全对，屏上只显示前 16 行
         * 旧像素）。 */
        if (!painterOutlineGlyphBuildable(&self->m_state.m_font, cp, scale))
            return adv;
#if XPLATFORMINTEGRATION_ON && XGPU_ON
        if (self->m_gpuActive)
        {
            int deviceX = x;
            int deviceY = baselineY;
            if (painterGpuTextDevicePoint(self, x, baselineY,
                                          &deviceX, &deviceY) &&
                painterGpuDrawOutlineGlyph(self, deviceX, deviceY, cp, color,
                                           scale, NULL))
                return adv;
            painterGpuFallback(self); /* 降级后继续软件补画本字形。 */
        }
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
        (void)painterDrawOutlineGlyph(self, x, baselineY, cp, color, scale,
                                      NULL, NULL);
        return adv;
    }
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */
    {
        unsigned char glyphData[XFONT_BITMAP_MAX_HEIGHT *
                                 XFONT_BITMAP_MAX_ROW_BYTES];
        XFontGlyphDsc dsc;
        PainterBitmapFontTable glyphTable = table;
        if (!painterLoadGlyph(&self->m_state.m_font, cp, &glyphTable, &dsc,
                              glyphData, sizeof(glyphData)))
            return adv;
        painter8x16DrawGlyphScaled(self, x, baselineY, color,
                                   glyphData, scale, &glyphTable, &dsc);
    }
    return adv;
}

int XPainter_textWidthRange(const XFont* font, const char* utf8,
                            int startByte, int endByte)
{
    char capBuf[256];
    char* capHeap = NULL;
    size_t capLen = 0u;
    const char* text;
    int width;
    /* [FONT-CAP] 与绘制同源：先变换再度量。字节区间语义依赖映射表的
       等长不变量（见 painterApplyCapitalization 块注）——变换前后码点
       边界一致，startByte/endByte 可原样沿用；防御式核对总长（当前
       映射表不可能不等长，理论不可达），不一致时退回原文测量——宁可
       不变换也不错位输出（宽度/绘制两侧同源回落）。 */
    text = painterApplyCapitalization(font, utf8, capBuf, sizeof(capBuf),
                                      &capHeap, &capLen);
    if (text != utf8 && capLen != XStrlen(utf8))
    {
        if (capHeap) XFree_System(capHeap);
        text = utf8;
    }
    width = painterTextWidthRangeImpl(font, text, startByte, endByte);
    if (capHeap) XFree_System(capHeap);
    return width;
}

/** @brief textWidthRange 原实现（capitalization 同源变换之后的区间度量主体）。 */
static int painterTextWidthRangeImpl(const XFont* font, const char* utf8,
                                     int startByte, int endByte)
{
    PainterBitmapFontTable table = painterBitmapFont(font);
    const char* p;
    const char* end;
    float scale;
    int width = 0;
    if (!utf8 || startByte < 0)
        return 0;
    scale = painterBitmapScaleForTable(font, &table);
    p = utf8 + startByte;
    end = utf8 + endByte;
    if (endByte >= 0 && end < p)
        return 0;
    while (p < end)
    {
        uint32_t cp = painter8x16DecodeNextBounded(&p, end);
        if (cp == 0u)
            break;
        width += painterCodepointAdvance(font, &table, scale, cp);
    }
    return width;
}

#if (XPAINTER_SHAPE_ON) || (XPAINTER_POLYGON_ON) || (XPAINTER_PATH_ON)
/** @brief 判断当前画刷是否要填充形状内部。 */
static bool painterBrushShouldFill(XPainter* self)
{
    if (!self) return false;
#if XPAINTER_BRUSH_ON
    return self->m_state.m_brush.m_style != XPainterBrushStyle_NoBrush;
#else
    return true;
#endif
}

/** @brief 折线/多边形顶点超限扩容（对标 Qt：QPaintEngineEx 不截断顶点）。
 *  @details 顶点数超过栈内容量时，从 XMemory 体系一次性分配可容纳
 *           count 个顶点的双数组块（xs 与 ys 同块，单次分配/释放配对）；
 *           分配失败返回 false，不改动调用方状态（零副作用）。
 *  @return 成功把 *xs/*ys 指向堆缓冲返回 true；count 非法或内存不足返回 false。 */
static bool painterPolyPointsReserve(float** xs, float** ys, int count)
{
    float* block;
    if (!xs || !ys || count <= 0 ||
        (size_t)count > ((size_t)-1) / sizeof(float) / 2u)
        return false;
    block = (float*)XMalloc_System((size_t)count * sizeof(float) * 2u);
    if (!block) return false;
    *xs = block;
    *ys = block + count;
    return true;
}

/** @brief 用画线方式连接一组用户空间浮点顶点（画刷样式不参与）。 */
static bool painterDrawPolyLineFloat(XPainter* self,
                                     const float* uxs, const float* uys,
                                     int n, bool close)
{
    int i;
    if (!self || n < 2) return self != NULL;
    for (i = 0; i + 1 < n; ++i)
    {
        if (!XPainter_drawLine(self, painterRound(uxs[i]), painterRound(uys[i]),
                               painterRound(uxs[i + 1]),
                               painterRound(uys[i + 1])))
            return false;
    }
    /* 闭合请求对两点多边形同样有效：Qt 会把末点重新连接到首点，
       因而产生与正向边重合的反向边；开放折线传 close=false，不受影响。 */
    if (close && n >= 2)
        return XPainter_drawLine(self, painterRound(uxs[n - 1]),
                                 painterRound(uys[n - 1]),
                                 painterRound(uxs[0]),
                                 painterRound(uys[0]));
    return true;
}
#endif /* XPAINTER_SHAPE_ON || XPAINTER_POLYGON_ON || XPAINTER_PATH_ON */

#if XPAINTER_SHAPE_ON
bool XPainter_drawEllipse(XPainter* self, const XRect* rect)
{
    float xs[XPAINTER_POLY_MAX_POINTS];
    float ys[XPAINTER_POLY_MAX_POINTS];
    float cx, cy, rx, ry;
    int n;
    XRect normalized;
    if (!self) return false;
    if (!rect) return true;
    if (self->m_deviceKind == XPainterDevice_None) return false;
    normalized = XRect_normalized(rect);
    if (normalized.width <= 0 || normalized.height <= 0) return true;
    if (self->m_drawShape)
        return self->m_drawShape(self, XPainterShapeOp_Ellipse, &normalized,
                                 0, 0, painterBrushShouldFill(self), 0, 0);
    painterEllipseParams(&normalized, &cx, &cy, &rx, &ry);
    if (painterBrushShouldFill(self))
    {
        painterArcPoints(cx, cy, rx, ry, 0.0f, 6.283185307179586f,
                         64, xs, ys, &n);
        if (!painterFillPolygonShape(self, n, xs, ys,
                                     XPainterFillRule_OddEven))
            return false;
    }
    painterArcPoints(cx, cy, rx, ry, 0.0f, 6.283185307179586f,
                     32, xs, ys, &n);
        if (!painterDrawPolyLineFloat(self, xs, ys, n, true))
            return false;
    return true;
}

bool XPainter_drawEllipse_2(XPainter* self, float cx, float cy,
                            float rx, float ry)
{
    float xs[XPAINTER_POLY_MAX_POINTS];
    float ys[XPAINTER_POLY_MAX_POINTS];
    int n;
    XRect rect;
    if (!self) return false;
    /* 对标 QPainter::drawEllipse(const QRectF&) 的浮点口径：以中心+半径
       直接给出椭圆几何；非有限坐标不产生可见输出，负半径按
       QRectF::normalized 的几何边交换规则取正，非正半径（零尺寸外接
       矩形）视为无操作。 */
    if (!isfinite(cx) || !isfinite(cy) ||
        !isfinite(rx) || !isfinite(ry))
        return true;
    if (rx < 0.0f) rx = -rx;
    if (ry < 0.0f) ry = -ry;
    if (rx <= 0.0f || ry <= 0.0f) return true;
    if (self->m_deviceKind == XPainterDevice_None) return false;
    if (self->m_drawShape)
    {
        /* 形状高层回调（录制/GPU 原语）契约为整型外接矩形：按
           painterRound 取整后复用 drawEllipse 的完整管线。 */
        rect.x = painterRound(cx - rx);
        rect.y = painterRound(cy - ry);
        rect.width = painterRound(cx + rx) - rect.x;
        rect.height = painterRound(cy + ry) - rect.y;
        if (rect.width <= 0 || rect.height <= 0) return true;
        return XPainter_drawEllipse(self, &rect);
    }
    /* 软件浮点路径：与 drawEllipse 内联分支同源（64 段扫描填充 +
       32 段闭合描边），中心/半径不经整型外接矩形往返，保留浮点精度
       经过既有变换/裁剪/透明度/合成管线。 */
    if (painterBrushShouldFill(self))
    {
        painterArcPoints(cx, cy, rx, ry, 0.0f, 6.283185307179586f,
                         64, xs, ys, &n);
        if (!painterFillPolygonShape(self, n, xs, ys,
                                     XPainterFillRule_OddEven))
            return false;
    }
    painterArcPoints(cx, cy, rx, ry, 0.0f, 6.283185307179586f,
                     32, xs, ys, &n);
    if (!painterDrawPolyLineFloat(self, xs, ys, n, true))
        return false;
    return true;
}

bool XPainter_drawArc(XPainter* self, const XRect* rect,
                      int startAngle, int spanAngle)
{
    float xs[XPAINTER_POLY_MAX_POINTS];
    float ys[XPAINTER_POLY_MAX_POINTS];
    float cx, cy, rx, ry;
    float deg0, degS;
    int n;
    XRect normalized;
    if (!self) return false;
    if (!rect) return true;
    if (self->m_deviceKind == XPainterDevice_None) return false;
    normalized = XRect_normalized(rect);
    if (normalized.width <= 0 || normalized.height <= 0) return true;
    if (spanAngle == 0) return true;
    if (self->m_drawShape)
        return self->m_drawShape(self, XPainterShapeOp_Arc, &normalized,
                                 startAngle, spanAngle, false, 0, 0);
    painterEllipseParams(&normalized, &cx, &cy, &rx, &ry);
    deg0 = (float)startAngle / 16.0f;
    degS = (float)painterClampArcSpan(spanAngle) / 16.0f;
    painterArcPoints(cx, cy, rx, ry,
                     deg0 * XPAINTER_DEG_TO_RAD, degS * XPAINTER_DEG_TO_RAD,
                     32, xs, ys, &n);
    return painterDrawPolyLineFloat(self, xs, ys, n, false);
}

bool XPainter_drawPie(XPainter* self, const XRect* rect,
                      int startAngle, int spanAngle)
{
    float xs[XPAINTER_POLY_MAX_POINTS];
    float ys[XPAINTER_POLY_MAX_POINTS];
    float polyX[XPAINTER_POLY_MAX_POINTS];
    float polyY[XPAINTER_POLY_MAX_POINTS];
    float cx, cy, rx, ry;
    float deg0, degS;
    int n;
    int i;
    XRect normalized;
    if (!self) return false;
    if (!rect) return true;
    if (self->m_deviceKind == XPainterDevice_None) return false;
    normalized = XRect_normalized(rect);
    if (normalized.width <= 0 || normalized.height <= 0) return true;
    if (spanAngle == 0) return true;
    if (startAngle > 360 * 16 || startAngle < 0)
    {
        startAngle %= 360 * 16;
        if (startAngle < 0) startAngle += 360 * 16;
    }
    if (self->m_drawShape)
        return self->m_drawShape(self, XPainterShapeOp_Pie, &normalized,
                                 startAngle, spanAngle,
                                 painterBrushShouldFill(self), 0, 0);
    painterEllipseParams(&normalized, &cx, &cy, &rx, &ry);
    deg0 = (float)startAngle / 16.0f;
    degS = (float)painterClampArcSpan(spanAngle) / 16.0f;
    painterArcPoints(cx, cy, rx, ry,
                     deg0 * XPAINTER_DEG_TO_RAD, degS * XPAINTER_DEG_TO_RAD,
                     32, xs, ys, &n);
    if (painterBrushShouldFill(self))
    {
        polyX[0] = cx; polyY[0] = cy;
        for (i = 0; i < n; ++i) { polyX[1 + i] = xs[i]; polyY[1 + i] = ys[i]; }
        if (!painterFillPolygonShape(self, n + 1, polyX, polyY,
                                     XPainterFillRule_OddEven))
            return false;
    }
    /* 轮廓：圆心 → 起始点 → 弧 → 终点 → 圆心 */
    if (n > 0 && !XPainter_drawLine(self, painterRound(cx), painterRound(cy),
                                    painterRound(xs[0]), painterRound(ys[0])))
        return false;
    if (!painterDrawPolyLineFloat(self, xs, ys, n, false))
        return false;
    if (n > 0 && !XPainter_drawLine(self, painterRound(xs[n - 1]),
                                    painterRound(ys[n - 1]),
                                    painterRound(cx), painterRound(cy)))
        return false;
    return true;
}

bool XPainter_drawChord(XPainter* self, const XRect* rect,
                        int startAngle, int spanAngle)
{
    float xs[XPAINTER_POLY_MAX_POINTS];
    float ys[XPAINTER_POLY_MAX_POINTS];
    float cx, cy, rx, ry;
    float deg0, degS;
    int n;
    XRect normalized;
    if (!self) return false;
    if (!rect) return true;
    if (self->m_deviceKind == XPainterDevice_None) return false;
    normalized = XRect_normalized(rect);
    if (normalized.width <= 0 || normalized.height <= 0) return true;
    if (spanAngle == 0) return true;
    if (self->m_drawShape)
        return self->m_drawShape(self, XPainterShapeOp_Chord, &normalized,
                                 startAngle, spanAngle,
                                 painterBrushShouldFill(self), 0, 0);
    painterEllipseParams(&normalized, &cx, &cy, &rx, &ry);
    deg0 = (float)startAngle / 16.0f;
    degS = (float)painterClampArcSpan(spanAngle) / 16.0f;
    painterArcPoints(cx, cy, rx, ry,
                     deg0 * XPAINTER_DEG_TO_RAD, degS * XPAINTER_DEG_TO_RAD,
                     32, xs, ys, &n);
    if (n >= 3 && painterBrushShouldFill(self))
        if (!painterFillPolygonShape(self, n, xs, ys,
                                     XPainterFillRule_OddEven))
            return false;
    return painterDrawPolyLineFloat(self, xs, ys, n, true); /* 闭合弦 */
}

bool XPainter_drawRoundedRect(XPainter* self, const XRect* rect,
                              int xRadius, int yRadius)
{
    float xs[XPAINTER_POLY_MAX_POINTS];
    float ys[XPAINTER_POLY_MAX_POINTS];
    float xr = (float)xRadius, yr = (float)yRadius;
    int count = 0;
    int perCorner;
    int x, y, w, h;
    XRect normalized;
    if (!self) return false;
    if (!rect) return false;
    if (self->m_deviceKind == XPainterDevice_None) return false;
    normalized = XRect_normalized(rect);
    x = normalized.x; y = normalized.y; w = normalized.width; h = normalized.height;
    if (w <= 0 || h <= 0) return true;
    /* Qt 在扩展引擎分派之前处理非正半径：任一半径小于等于零时
       直接退化为普通矩形，因此不能把该输入交给圆角专用回调。 */
    if (xr <= 0.0f || yr <= 0.0f)
        return XPainter_drawRect(self, rect);
    if (self->m_drawShape)
        return self->m_drawShape(self, XPainterShapeOp_RoundedRect, &normalized,
                                 0, 0, painterBrushShouldFill(self),
                                 xRadius, yRadius);
    if (xr > (float)w * 0.5f) xr = (float)w * 0.5f;
    if (yr > (float)h * 0.5f) yr = (float)h * 0.5f;
    perCorner = 6;
    /* [右/底边内收 1px 2026-11-11 对齐栅格裁剪口径] 旧写法右/底直边取
     * x+w / y+h（Qt QRect 的**排他**边界语义），而本引擎的矩形裁剪
     * （XRegion/XWidget 脏区）与 fillRect 的填充域都是**含端点**
     * （x..x+w-1 / y..y+h-1）⇒ 任何在矩形裁剪内描边圆角框的调用
     * （样式表子件 chrome 的 save/clip/restore，XStyleSheetStyle.c
     * xsss2_clipExclude）右/底直边整体落在裁剪外被吞掉——滑块把手
     * QSS 边框只画「开口括号」（亮色把手缺上/右边，1280x800 走查
     * 实锅；radius=0 的直角路径走 xsss2_ruleBorder 自画的四边线、
     * 含端点，故完好——两路径口径分裂即本 bug 的对照证据）。
     * 对齐 Qt 可观察行为：1px 画笔的 rect/rounded 描边落在矩形
     * **内部**（qpaintengine_raster 的整数化不外扩）。这里把四角
     * 圆心与右/底直边统一收进含端点边界（right=x+w-1、bottom=y+h-1）；
     * 填充多边形随之内收 1px，与 fillRect 的填充域一致。 */
    {
        int i;
        const float rightEdge = (float)x + (float)w - 1.0f;
        const float bottomEdge = (float)y + (float)h - 1.0f;
        float cx0 = (float)x + xr, cy0 = (float)y + yr;
        float cx1 = rightEdge - xr, cy1 = (float)y + yr;
        float cx2 = rightEdge - xr, cy2 = bottomEdge - yr;
        float cx3 = (float)x + xr, cy3 = bottomEdge - yr;
        xs[count] = cx1; ys[count] = (float)y; ++count; /* 顶边右端 */
        /* 右上角：从 -90° 到 0° */
        for (i = 0; i <= perCorner; ++i)
        {
            float a = -90.0f + 90.0f * (float)i / (float)perCorner;
            float r = a * XPAINTER_DEG_TO_RAD;
            xs[count] = cx1 + xr * cosf(r); ys[count] = cy1 + yr * sinf(r);
            ++count;
        }
        /* 右边 */
        xs[count] = rightEdge; ys[count] = cy2; ++count;
        /* 右下角：0°→90° */
        for (i = 1; i <= perCorner; ++i)
        {
            float a = 90.0f * (float)i / (float)perCorner;
            float r = a * XPAINTER_DEG_TO_RAD;
            xs[count] = cx2 + xr * cosf(r); ys[count] = cy2 + yr * sinf(r);
            ++count;
        }
        /* 底边 */
        xs[count] = cx3; ys[count] = bottomEdge; ++count;
        /* 左下角：90°→180° */
        for (i = 1; i <= perCorner; ++i)
        {
            float a = 90.0f + 90.0f * (float)i / (float)perCorner;
            float r = a * XPAINTER_DEG_TO_RAD;
            xs[count] = cx3 + xr * cosf(r); ys[count] = cy3 + yr * sinf(r);
            ++count;
        }
        /* 左边 */
        xs[count] = (float)x; ys[count] = cy0; ++count;
        /* 左上角：180°→270° */
        for (i = 1; i <= perCorner; ++i)
        {
            float a = 180.0f + 90.0f * (float)i / (float)perCorner;
            float r = a * XPAINTER_DEG_TO_RAD;
            xs[count] = cx0 + xr * cosf(r); ys[count] = cy0 + yr * sinf(r);
            ++count;
        }
        xs[count] = cx1; ys[count] = (float)y; ++count;
    }
    if (painterBrushShouldFill(self) && count >= 3)
        if (!painterFillPolygonShape(self, count, xs, ys,
                                     XPainterFillRule_OddEven))
            return false;
    return painterDrawPolyLineFloat(self, xs, ys, count, true);
}
#endif /* XPAINTER_SHAPE_ON */

#if XPAINTER_POLYGON_ON
bool XPainter_drawPolyline(XPainter* self, const XPoint* points, int count)
{
    float stackXs[XPAINTER_POLY_MAX_POINTS];
    float stackYs[XPAINTER_POLY_MAX_POINTS];
    float* xs = stackXs;
    float* ys = stackYs;
    int i;
    bool ok;
    if (!self) return false;
    if (!points || count < 2) return true;
    if (self->m_deviceKind == XPainterDevice_None) return false;
    if (self->m_drawPolyline)
        return self->m_drawPolyline(self, points, count);
    /* 对标 Qt：QPainter::drawPolyline 不截断顶点；超过栈容量时改用
       XMemory 堆缓冲（超限扩容），消除静默截断。 */
    if (count > XPAINTER_POLY_MAX_POINTS &&
        !painterPolyPointsReserve(&xs, &ys, count))
        return false;
    for (i = 0; i < count; ++i) { xs[i] = (float)points[i].x; ys[i] = (float)points[i].y; }
    ok = painterDrawPolyLineFloat(self, xs, ys, count, false);
    if (xs != stackXs)
    {
        /* 堆缓冲与栈缓冲配对释放：xs/ys 同块，仅释放一次。 */
        XFree_System(xs);
    }
    return ok;
}

bool XPainter_drawPolygon(XPainter* self, const XPoint* points, int count,
                          XPainterFillRule fillRule)
{
    float stackXs[XPAINTER_POLY_MAX_POINTS];
    float stackYs[XPAINTER_POLY_MAX_POINTS];
    float* xs = stackXs;
    float* ys = stackYs;
    int i;
    bool ok;
    if (!self) return false;
    if (!points || count < 2) return true;
    if (self->m_deviceKind == XPainterDevice_None) return false;
    if (fillRule != XPainterFillRule_Winding)
        fillRule = XPainterFillRule_OddEven;
    if (self->m_drawPolygon)
        return self->m_drawPolygon(self, points, count,
                                   painterBrushShouldFill(self), fillRule);
    /* 对标 Qt：QPainter::drawPolygon 不截断顶点；超过栈容量时改用
       XMemory 堆缓冲（超限扩容），消除静默截断。 */
    if (count > XPAINTER_POLY_MAX_POINTS &&
        !painterPolyPointsReserve(&xs, &ys, count))
        return false;
    for (i = 0; i < count; ++i) { xs[i] = (float)points[i].x; ys[i] = (float)points[i].y; }
    ok = true;
    if (count >= 3 && painterBrushShouldFill(self))
        ok = painterFillPolygonShape(self, count, xs, ys, fillRule);
    if (ok)
        /* Qt QPainter::drawPolygon() 将首点隐式连接到末点，即使仅给出
           两个顶点也会形成闭合轮廓（第二条边与第一条边重合）。保持
           count==2 的闭合语义，避免与 QPaintEngineEx::drawPolygon()
           （qpainter.cpp:4558-4588、qpaintengineex.cpp:903-912）不一致；
           三点及以上仍按通常多边形闭合。 */
        ok = painterDrawPolyLineFloat(self, xs, ys, count, count >= 2);
    if (xs != stackXs)
    {
        /* 堆缓冲与栈缓冲配对释放：xs/ys 同块，仅释放一次。 */
        XFree_System(xs);
    }
    return ok;
}

bool XPainter_drawConvexPolygon(XPainter* self, const XPoint* points,
                                int count)
{
    /* Qt 的 drawConvexPolygon 始终用当前画刷填充、当前画笔描边；
     * 当前与 drawPolygon 共用扫描线实现，不区分凸凹性。 */
    return XPainter_drawPolygon(self, points, count,
                                XPainterFillRule_OddEven);
}
bool XPainter_drawPoints(XPainter* self, const XPoint* points, int count)
{
    int i;
    if (!self) return false;
    if (!points || count <= 0) return true;
    if (self->m_deviceKind == XPainterDevice_None) return false;
    if (self->m_drawPoints)
        return self->m_drawPoints(self, points, count);
    for (i = 0; i < count; ++i)
        if (!XPainter_drawPoint(self, points[i].x, points[i].y))
            return false;
    return true;
}
#endif /* XPAINTER_POLYGON_ON */

#if XPAINTER_PATH_ON
/* ========== QPainterPath 风格路径实现（对标 Qt 6.8 QPainterPath） ========== */

static bool painterPathEnsure(XPainterPath* self, int extra)
{
    int newCapacity;
    XPainterPathElement* p;
    if (!self) return false;
    if (extra <= 0) return true;
    if (self->m_elementCount + extra <= self->m_elementCapacity)
        return true;
    newCapacity = self->m_elementCapacity > 0 ? self->m_elementCapacity : 16;
    while (newCapacity < self->m_elementCount + extra)
        newCapacity *= 2;
    p = (XPainterPathElement*)XRealloc_System(
            self->m_elements, (size_t)newCapacity * sizeof(XPainterPathElement));
    if (!p) return false;
    self->m_elements = p;
    self->m_elementCapacity = newCapacity;
    return true;
}

static bool painterPathAppendElt(XPainterPath* self, XPainterPathElementType type,
                                 float x1, float y1, float x2, float y2,
                                 float x3, float y3)
{
    XPainterPathElement* e;
    if (!self) return false;
    if (!painterPathEnsure(self, 1)) return false;
    e = &self->m_elements[self->m_elementCount++];
    e->m_type = type;
    e->m_x1 = x1; e->m_y1 = y1;
    e->m_x2 = x2; e->m_y2 = y2;
    e->m_x3 = x3; e->m_y3 = y3;
    return true;
}

static bool painterPathAppendCubic(XPainterPath* self,
                                   float c1x, float c1y,
                                   float c2x, float c2y,
                                   float x, float y)
{
    /* 一次性预留三个元素，避免内存不足时留下半条曲线。 */
    if (!self || !painterPathEnsure(self, 3)) return false;
    if (!painterPathAppendElt(self, XPainterPathElement_CurveTo,
                              c1x, c1y, 0.0f, 0.0f, 0.0f, 0.0f))
        return false;
    if (!painterPathAppendElt(self, XPainterPathElement_CurveToData,
                              c2x, c2y, 0.0f, 0.0f, 0.0f, 0.0f))
        return false;
    return painterPathAppendElt(self, XPainterPathElement_CurveToData,
                                x, y, 0.0f, 0.0f, 0.0f, 0.0f);
}

void XPainterPath_init(XPainterPath* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
}

void XPainterPath_deinit(XPainterPath* self)
{
    if (!self) return;
    XFree_System(self->m_elements);
    XMemset(self, 0, sizeof(*self));
}

bool XPainterPath_moveTo(XPainterPath* self, float x, float y)
{
    bool ok;
    if (!self) return false;
    if (!isfinite(x) || !isfinite(y)) return true;
    if (self->m_elementCount > 0 &&
        self->m_elements[self->m_elementCount - 1].m_type ==
            XPainterPathElement_MoveTo)
    {
        /* QPainterPath::moveTo() 合并连续 MoveTo，而不是追加无效元素。 */
        self->m_elements[self->m_elementCount - 1].m_x1 = x;
        self->m_elements[self->m_elementCount - 1].m_y1 = y;
        self->m_currentX = x;
        self->m_currentY = y;
        self->m_subpathStartX = x;
        self->m_subpathStartY = y;
        self->m_requireMoveTo = false;
        return true;
    }
    ok = painterPathAppendElt(self, XPainterPathElement_MoveTo,
                              x, y, 0.0f, 0.0f, 0.0f, 0.0f);
    if (!ok) return false;
    self->m_currentX = x;
    self->m_currentY = y;
    self->m_subpathStartX = x;
    self->m_subpathStartY = y;
    self->m_requireMoveTo = false;
    return true;
}

bool XPainterPath_lineTo(XPainterPath* self, float x, float y)
{
    bool ok;
    if (!self || !isfinite(x) || !isfinite(y)) return self != NULL;
    if (self->m_elementCount == 0 && !XPainterPath_moveTo(self, 0.0f, 0.0f))
        return false;
    if (self->m_requireMoveTo)
    {
        if (!painterPathAppendElt(self, XPainterPathElement_MoveTo,
                                  self->m_currentX, self->m_currentY,
                                  0.0f, 0.0f, 0.0f, 0.0f))
            return false;
        self->m_subpathStartX = self->m_currentX;
        self->m_subpathStartY = self->m_currentY;
        self->m_requireMoveTo = false;
    }
    if (self->m_currentX == x && self->m_currentY == y)
        return true;
    ok = painterPathAppendElt(self, XPainterPathElement_LineTo,
                              x, y, 0.0f, 0.0f, 0.0f, 0.0f);
    if (!ok) return false;
    self->m_currentX = x;
    self->m_currentY = y;
    return true;
}

bool XPainterPath_quadTo(XPainterPath* self, float cx, float cy,
                         float x, float y)
{
    float c1x;
    float c1y;
    float c2x;
    float c2y;
    bool ok;
    if (!self || !isfinite(cx) || !isfinite(cy) ||
        !isfinite(x) || !isfinite(y))
        return self != NULL;
    if (self->m_elementCount == 0 && !XPainterPath_moveTo(self, 0.0f, 0.0f))
        return false;
    if (self->m_currentX == cx && self->m_currentY == cy &&
        cx == x && cy == y)
        return true;
    /* Qt 将二次曲线转换为三次曲线后再交给 cubicTo()。 */
    c1x = (self->m_currentX + 2.0f * cx) / 3.0f;
    c1y = (self->m_currentY + 2.0f * cy) / 3.0f;
    c2x = (x + 2.0f * cx) / 3.0f;
    c2y = (y + 2.0f * cy) / 3.0f;
    if (self->m_requireMoveTo)
    {
        if (!painterPathAppendElt(self, XPainterPathElement_MoveTo,
                                  self->m_currentX, self->m_currentY,
                                  0.0f, 0.0f, 0.0f, 0.0f))
            return false;
        self->m_subpathStartX = self->m_currentX;
        self->m_subpathStartY = self->m_currentY;
        self->m_requireMoveTo = false;
    }
    ok = painterPathAppendCubic(self, c1x, c1y, c2x, c2y, x, y);
    if (!ok) return false;
    self->m_currentX = x;
    self->m_currentY = y;
    return true;
}

bool XPainterPath_cubicTo(XPainterPath* self, float c1x, float c1y,
                          float c2x, float c2y, float x, float y)
{
    bool ok;
    if (!self || !isfinite(c1x) || !isfinite(c1y) ||
        !isfinite(c2x) || !isfinite(c2y) ||
        !isfinite(x) || !isfinite(y))
        return self != NULL;
    if (self->m_elementCount == 0 && !XPainterPath_moveTo(self, 0.0f, 0.0f))
        return false;
    if (self->m_currentX == c1x && self->m_currentY == c1y &&
        c1x == c2x && c1y == c2y && c2x == x && c2y == y)
        return true;
    if (self->m_requireMoveTo)
    {
        if (!painterPathAppendElt(self, XPainterPathElement_MoveTo,
                                  self->m_currentX, self->m_currentY,
                                  0.0f, 0.0f, 0.0f, 0.0f))
            return false;
        self->m_subpathStartX = self->m_currentX;
        self->m_subpathStartY = self->m_currentY;
        self->m_requireMoveTo = false;
    }
    ok = painterPathAppendCubic(self, c1x, c1y, c2x, c2y, x, y);
    if (!ok) return false;
    self->m_currentX = x;
    self->m_currentY = y;
    return true;
}

bool XPainterPath_closeSubpath(XPainterPath* self)
{
    if (!self) return false;
    /* Qt 对空路径 closeSubpath() 规定为无操作。 */
    if (self->m_elementCount == 0) return true;
    /* QPainterPathPrivate::close() 只在末点尚未回到子路径起点时补一条
       LineTo；Qt 不把 CloseSubpath 作为公开 ElementType 存入元素数组。 */
    if (fabsf(self->m_currentX - self->m_subpathStartX) > 1.0e-5f ||
        fabsf(self->m_currentY - self->m_subpathStartY) > 1.0e-5f)
    {
        if (!painterPathAppendElt(self, XPainterPathElement_LineTo,
                                  self->m_subpathStartX, self->m_subpathStartY,
                                  0.0f, 0.0f, 0.0f, 0.0f))
            return false;
    }
    self->m_currentX = self->m_subpathStartX;
    self->m_currentY = self->m_subpathStartY;
    self->m_requireMoveTo = true;
    return true;
}

bool XPainterPath_addRect(XPainterPath* self, const XRect* rect)
{
    float x1, y1, x2, y2;
    bool ok;
    if (!self || !rect) return false;
    /* QRectF::addRect 对 Null（宽高均为零）矩形是无操作；单轴为零或
       负尺寸仍会生成对应的退化/反向子路径。 */
    if (rect->width == 0 && rect->height == 0)
        return true;
    x1 = (float)rect->x;
    y1 = (float)rect->y;
    x2 = x1 + (float)rect->width;
    y2 = y1 + (float)rect->height;
    ok = XPainterPath_moveTo(self, x1, y1);
    ok = ok && XPainterPath_lineTo(self, x2, y1);
    ok = ok && XPainterPath_lineTo(self, x2, y2);
    ok = ok && XPainterPath_lineTo(self, x1, y2);
    ok = ok && XPainterPath_closeSubpath(self);
    return ok;
}

bool XPainterPath_addEllipse(XPainterPath* self, const XRect* rect)
{
    int i;
    float cx, cy, rx, ry;
    bool ok;
    const int segments = 64;
    if (!self || !rect)
        return false;
    /* QRectF::isNull() 仅在宽高同时为零时成立；Qt 对负尺寸和单轴
       零尺寸仍建立退化椭圆子路径。 */
    if (rect->width == 0 && rect->height == 0)
        return true;
    cx = (float)rect->x + (float)rect->width * 0.5f;
    cy = (float)rect->y + (float)rect->height * 0.5f;
    rx = (float)rect->width * 0.5f;
    ry = (float)rect->height * 0.5f;
    ok = XPainterPath_moveTo(self, cx + rx, cy);
    for (i = 1; i <= segments; ++i)
    {
        float a = 6.283185307179586f * (float)i / (float)segments;
        ok = ok && XPainterPath_lineTo(self, cx + rx * cosf(a),
                                       cy + ry * sinf(a));
    }
    ok = ok && XPainterPath_closeSubpath(self);
    return ok;
}

int XPainterPath_elementCount(const XPainterPath* self)
{
    return self ? self->m_elementCount : 0;
}

void XPainterPath_currentPosition(const XPainterPath* self,
                                  float* x, float* y)
{
    if (!self) return;
    if (x) *x = self->m_currentX;
    if (y) *y = self->m_currentY;
}

void XPainterPath_setFillRule(XPainterPath* self, XPainterFillRule rule)
{
    if (!self) return;
    /* 与 XPainter_drawPolygon 同口径：非法值回退 OddEvenFill
       （Qt::OddEvenFill=0、Qt::WindingFill=1）。 */
    if (rule != XPainterFillRule_Winding)
        rule = XPainterFillRule_OddEven;
    self->m_fillRule = rule;
}

/* ==================== 路径补齐 API（对标 QPainterPath 全量） ==================== */

void XPainterPath_clear(XPainterPath* self)
{
    if (!self) return;
    /* 保留已分配缓冲（与 Qt 的 clear 只复位计数一致）。 */
    self->m_elementCount = 0;
    self->m_currentX = 0.0f;
    self->m_currentY = 0.0f;
    self->m_subpathStartX = 0.0f;
    self->m_subpathStartY = 0.0f;
    self->m_requireMoveTo = false;
}

void XPainterPath_reserve(XPainterPath* self, int size)
{
    XPainterPathElement* grown;
    if (!self || size <= self->m_elementCapacity) return;
    grown = (XPainterPathElement*)XMalloc_System(
        sizeof(XPainterPathElement) * (size_t)size);
    if (!grown) return;
    if (self->m_elements && self->m_elementCount > 0)
        XMemcpy(grown, self->m_elements,
                sizeof(XPainterPathElement) * (size_t)self->m_elementCount);
    if (self->m_elements) XFree_System(self->m_elements);
    self->m_elements = grown;
    self->m_elementCapacity = size;
}

int XPainterPath_capacity(const XPainterPath* self)
{ return self ? self->m_elementCapacity : 0; }

bool XPainterPath_isEmpty(const XPainterPath* self)
{ return !self || self->m_elementCount <= 0; }

/* ---- 圆弧：把椭圆弧离散为三次贝塞尔链 ---- */

/** @brief 追加一段椭圆弧（角度制、逆时针为正），内部转 CubicTo 链。
 * @param self 目标路径。
 * @param rect 椭圆包围盒。
 * @param startDeg 起始角（度）。
 * @param sweepDeg 扫掠角（度）。
 * @param moveFirst 是否先 moveTo 到起点。
 * @return 无返回值。
 */
static void painterPathAppendArc(XPainterPath* self, const XRect* rect,
                                 float startDeg, float sweepDeg,
                                 bool moveFirst)
{
    double PI = 3.14159265358979323846;
    double cx;
    double cy;
    double rx;
    double ry;
    double a0;
    double sweep;
    int segs;
    int i;
    if (!self || !rect) return;
    if (rect->width <= 0 || rect->height <= 0) return;
    cx = rect->x + rect->width / 2.0;
    cy = rect->y + rect->height / 2.0;
    rx = rect->width / 2.0;
    ry = rect->height / 2.0;
    a0 = (double)startDeg * PI / 180.0;
    sweep = (double)sweepDeg * PI / 180.0;
    /* 每段 <= 90°，与 Qt 的 arcTo 细分口径一致（保证精度）。 */
    segs = (int)(fabs(sweep) / (PI / 2.0));
    if (segs < 1) segs = 1;
    if (fabs(sweep) > 0.0) segs = (int)(fabs(sweep) / (PI / 2.0)) + 1;
    {
        double d = sweep / (double)segs;
        /* 三次贝塞尔逼近圆弧的控制点系数。 */
        double k = (4.0 / 3.0) * tan(d / 4.0);
        double t0 = a0;
        double px = cx + rx * cos(t0);
        double py = cy - ry * sin(t0);
        if (moveFirst) XPainterPath_moveTo(self, (float)px, (float)py);
        for (i = 0; i < segs; ++i) {
            double t1 = t0 + d;
            double p1x = px - k * rx * sin(t0);
            double p1y = py - k * ry * cos(t0);
            double p3x = cx + rx * cos(t1);
            double p3y = cy - ry * sin(t1);
            double p2x = p3x + k * rx * sin(t1);
            double p2y = p3y + k * ry * cos(t1);
            XPainterPath_cubicTo(self, (float)p1x, (float)p1y,
                                 (float)p2x, (float)p2y,
                                 (float)p3x, (float)p3y);
            px = p3x;
            py = p3y;
            t0 = t1;
        }
    }
}

void XPainterPath_arcMoveTo(XPainterPath* self, const XRect* rect, float angle)
{
    double PI = 3.14159265358979323846;
    double cx;
    double cy;
    double rx;
    double ry;
    if (!self || !rect || rect->width <= 0 || rect->height <= 0) return;
    cx = rect->x + rect->width / 2.0;
    cy = rect->y + rect->height / 2.0;
    rx = rect->width / 2.0;
    ry = rect->height / 2.0;
    XPainterPath_moveTo(self,
                        (float)(cx + rx * cos((double)angle * PI / 180.0)),
                        (float)(cy - ry * sin((double)angle * PI / 180.0)));
}

void XPainterPath_arcTo(XPainterPath* self, const XRect* rect,
                        float startAngle, float arcLength)
{
    painterPathAppendArc(self, rect, startAngle, arcLength, true);
}

/* ---- 图元追加 ---- */

void XPainterPath_addPolygon(XPainterPath* self, const XPointF* points,
                             int count, bool close)
{
    int i;
    if (!self || !points || count <= 0) return;
    XPainterPath_moveTo(self, points[0].x, points[0].y);
    for (i = 1; i < count; ++i)
        XPainterPath_lineTo(self, points[i].x, points[i].y);
    if (close) XPainterPath_closeSubpath(self);
}

void XPainterPath_addPath(XPainterPath* self, const XPainterPath* other)
{
    int i;
    if (!self || !other || !other->m_elements) return;
    if (other == self) return;   /* 自加为空操作（Qt 同语义） */
    for (i = 0; i < other->m_elementCount; ++i) {
        const XPainterPathElement* e = &other->m_elements[i];
        switch (e->m_type) {
        case XPainterPathElement_MoveTo:
            XPainterPath_moveTo(self, e->m_x1, e->m_y1);
            break;
        case XPainterPathElement_LineTo:
            XPainterPath_lineTo(self, e->m_x1, e->m_y1);
            break;
        case XPainterPathElement_CurveTo:
            /* CurveTo 后跟两个 CurveToData，一次性读三点。 */
            if (i + 2 < other->m_elementCount) {
                XPainterPath_cubicTo(self, e->m_x1, e->m_y1,
                                     other->m_elements[i + 1].m_x1,
                                     other->m_elements[i + 1].m_y1,
                                     other->m_elements[i + 2].m_x1,
                                     other->m_elements[i + 2].m_y1);
                i += 2;
            }
            break;
        default:
            break;
        }
    }
}

void XPainterPath_connectPath(XPainterPath* self, const XPainterPath* other)
{
    if (!self || !other || other->m_elementCount <= 0) return;
    /* 先连到对方起点（隐式 LineTo），再整条追加。 */
    XPainterPath_lineTo(self, other->m_elements[0].m_x1,
                        other->m_elements[0].m_y1);
    {
        XPainterPath* cp = (XPainterPath*)XMalloc_System(sizeof(XPainterPath));
        if (!cp) return;
        XPainterPath_init(cp);
        XPainterPath_addPath(cp, other);
        /* 跳过对方的首个 MoveTo（已用 LineTo 连过）。 */
        if (cp->m_elementCount > 0)
            XPainterPath_addPath(self, cp);
        XPainterPath_deinit(cp);
        XFree_System(cp);
    }
}

void XPainterPath_addRoundedRect(XPainterPath* self, const XRect* rect,
                                 float xRadius, float yRadius)
{
    float x0;
    float y0;
    float x1;
    float y1;
    float rx;
    float ry;
    if (!self || !rect || rect->width <= 0 || rect->height <= 0) return;
    x0 = (float)rect->x;
    y0 = (float)rect->y;
    x1 = x0 + (float)rect->width;
    y1 = y0 + (float)rect->height;
    rx = xRadius < 0.0f ? 0.0f : xRadius;
    ry = yRadius < 0.0f ? 0.0f : yRadius;
    /* 圆角不得大于半宽/半高（Qt 同约束）。 */
    if (rx > (x1 - x0) / 2.0f) rx = (x1 - x0) / 2.0f;
    if (ry > (y1 - y0) / 2.0f) ry = (y1 - y0) / 2.0f;
    if (rx <= 0.0f && ry <= 0.0f) {
        XPainterPath_addRect(self, rect);
        return;
    }
    {
        double PI = 3.14159265358979323846;
        double kx = rx * (1.0 - 0.5522847498307936);
        double ky = ry * (1.0 - 0.5522847498307936);
        (void)PI;
        XPainterPath_moveTo(self, x0 + rx, y0);
        XPainterPath_lineTo(self, x1 - rx, y0);
        XPainterPath_cubicTo(self, (float)(x1 - kx), y0, x1, (float)(y0 + ky),
                             x1, y0 + ry);
        XPainterPath_lineTo(self, x1, y1 - ry);
        XPainterPath_cubicTo(self, x1, (float)(y1 - ky),
                             (float)(x1 - kx), y1, x1 - rx, y1);
        XPainterPath_lineTo(self, x0 + rx, y1);
        XPainterPath_cubicTo(self, (float)(x0 + kx), y1, x0,
                             (float)(y1 - ky), x0, y1 - ry);
        XPainterPath_lineTo(self, x0, y0 + ry);
        XPainterPath_cubicTo(self, x0, (float)(y0 + ky),
                             (float)(x0 + kx), y0, x0 + rx, y0);
        XPainterPath_closeSubpath(self);
    }
}

/* ---- 变换与度量 ---- */

void XPainterPath_translate(XPainterPath* self, float dx, float dy)
{
    int i;
    if (!self || !self->m_elements) return;
    for (i = 0; i < self->m_elementCount; ++i) {
        self->m_elements[i].m_x1 += dx;
        self->m_elements[i].m_y1 += dy;
    }
    self->m_currentX += dx;
    self->m_currentY += dy;
    self->m_subpathStartX += dx;
    self->m_subpathStartY += dy;
}

void XPainterPath_controlPointRect(const XPainterPath* self, XRectF* out)
{
    /* 对标 QPainterPath::computeControlPointRect：**遍历全部元素**的
     * x/y 取极值——包含贝塞尔控制点，故比 boundingRect 大（后者只算
     * 曲线真实极值）。 */
    double minx;
    double maxx;
    double miny;
    double maxy;
    int i;
    if (!out) return;
    XRectF_init(out, 0.0f, 0.0f, 0.0f, 0.0f);
    if (!self || self->m_elementCount <= 0 || !self->m_elements) return;
    minx = maxx = self->m_elements[0].m_x1;
    miny = maxy = self->m_elements[0].m_y1;
    for (i = 1; i < self->m_elementCount; ++i) {
        const XPainterPathElement* e = &self->m_elements[i];
        if (e->m_x1 > maxx) maxx = e->m_x1;
        else if (e->m_x1 < minx) minx = e->m_x1;
        if (e->m_y1 > maxy) maxy = e->m_y1;
        else if (e->m_y1 < miny) miny = e->m_y1;
    }
    XRectF_init(out, (float)minx, (float)miny,
                (float)(maxx - minx), (float)(maxy - miny));
}

/** @brief 把路径离散成折线点（每段曲线固定细分），供长度/命中/多边形用。
 * @param self 目标路径。
 * @param out 输出点缓冲（可空，用于只计数）。
 * @param maxPoints 容量。
 * @param counts 子路径点数（可空）。
 * @param maxSubpaths counts 容量。
 * @param subpathOnly true=每子路径独立，false=合并为一段。
 * @return 实际写入总点数。
 */
static int painterPathFlatten(const XPainterPath* self, XPointF* out,
                              int maxPoints, int* counts, int maxSubpaths,
                              bool subpathOnly)
{
    int i;
    int used = 0;
    int sub = 0;
    int subStart = 0;
    float cx = 0.0f;
    float cy = 0.0f;
    float sx = 0.0f;
    float sy = 0.0f;
    bool moved = false;
    const int SUBDIV = 12;
    if (!self || !self->m_elements || self->m_elementCount <= 0) return 0;
    /* out==NULL 表示「只计数」：此时 maxPoints 无意义，按无上限处理，
     * 否则计数分支会被 used>=maxPoints 截断成 0（length/pointAtPercent
     * 恒 0 的根因）。 */
    if (!out) maxPoints = 0x7FFFFFF;
    for (i = 0; i < self->m_elementCount; ++i) {
        const XPainterPathElement* e = &self->m_elements[i];
        if (e->m_type == XPainterPathElement_MoveTo) {
            if (moved && subpathOnly && counts && sub < maxSubpaths) {
                counts[sub] = used - subStart;
                ++sub;
                subStart = used;
            }
            cx = e->m_x1;
            cy = e->m_y1;
            sx = cx;
            sy = cy;
            moved = true;
            if (out && used < maxPoints) {
                out[used].x = cx;
                out[used].y = cy;
            }
            ++used;
        } else if (e->m_type == XPainterPathElement_LineTo) {
            cx = e->m_x1;
            cy = e->m_y1;
            if (out && used < maxPoints) {
                out[used].x = cx;
                out[used].y = cy;
            }
            ++used;
        } else if (e->m_type == XPainterPathElement_CurveTo) {
            if (i + 2 < self->m_elementCount) {
                float c1x = e->m_x1;
                float c1y = e->m_y1;
                float c2x = self->m_elements[i + 1].m_x1;
                float c2y = self->m_elements[i + 1].m_y1;
                float ex = self->m_elements[i + 2].m_x1;
                float ey = self->m_elements[i + 2].m_y1;
                int k;
                for (k = 1; k <= SUBDIV; ++k) {
                    float t = (float)k / (float)SUBDIV;
                    float u = 1.0f - t;
                    float px = u * u * u * cx + 3.0f * u * u * t * c1x +
                               3.0f * u * t * t * c2x + t * t * t * ex;
                    float py = u * u * u * cy + 3.0f * u * u * t * c1y +
                               3.0f * u * t * t * c2y + t * t * t * ey;
                    if (out && used < maxPoints) {
                        out[used].x = px;
                        out[used].y = py;
                    }
                    ++used;
                }
                cx = ex;
                cy = ey;
                i += 2;
            }
        }
    }
    if (moved && subpathOnly && counts && sub < maxSubpaths) {
        counts[sub] = used - subStart;
        ++sub;
    }
    (void)sx;
    (void)sy;
    return used;
}

int XPainterPath_toSubpathPolygons(const XPainterPath* self, XPointF* out,
                                   int maxPoints, int* counts, int maxSubpaths)
{
    return painterPathFlatten(self, out, maxPoints, counts, maxSubpaths, true);
}

int XPainterPath_toFillPolygons(const XPainterPath* self, XPointF* out,
                                int maxPoints, int* counts, int maxSubpaths)
{
    /* 对标 QPainterPath::toFillPolygons（qpainterpath.cpp）：**不拆分自交**，
     * 而是把包围盒相交的子路径**合并成一条多边形**——OddEven 填充规则下
     * 内层子路径自然形成孔洞。 */
    enum { MAX_SUB = 16 };
    static XPointF pts[4096];
    int subCounts[MAX_SUB];
    XRectF bounds[MAX_SUB];
    int group[MAX_SUB];
    int n;
    int nSub = 0;
    int i;
    int j;
    int acc;
    int written = 0;
    int groups = 0;

    if (!self || self->m_elementCount <= 0) return 0;
    n = painterPathFlatten(self, pts, 4096, subCounts, MAX_SUB, true);
    if (n <= 0) return 0;
    acc = 0;
    while (nSub < MAX_SUB && acc < n) {
        if (subCounts[nSub] <= 0) break;
        acc += subCounts[nSub];
        ++nSub;
    }
    if (nSub <= 0) return 0;

    /* 各子路径包围盒 + 并查集初始化。 */
    acc = 0;
    for (i = 0; i < nSub; ++i) {
        float minx = pts[acc].x;
        float maxx = pts[acc].x;
        float miny = pts[acc].y;
        float maxy = pts[acc].y;
        for (j = 1; j < subCounts[i]; ++j) {
            const XPointF* q = &pts[acc + j];
            if (q->x < minx) minx = q->x;
            if (q->x > maxx) maxx = q->x;
            if (q->y < miny) miny = q->y;
            if (q->y > maxy) maxy = q->y;
        }
        XRectF_init(&bounds[i], minx, miny, maxx - minx, maxy - miny);
        group[i] = i;
        acc += subCounts[i];
    }

    /* 包围盒相交归并（并查集）。 */
    for (i = 0; i < nSub; ++i) {
        for (j = i + 1; j < nSub; ++j) {
            int hit = 0;
            if (bounds[i].width > 0.0f && bounds[i].height > 0.0f &&
                bounds[j].width > 0.0f && bounds[j].height > 0.0f) {
                hit = bounds[i].x < bounds[j].x + bounds[j].width &&
                      bounds[j].x < bounds[i].x + bounds[i].width &&
                      bounds[i].y < bounds[j].y + bounds[j].height &&
                      bounds[j].y < bounds[i].y + bounds[i].height;
            }
            if (hit && group[i] != group[j]) group[group[j]] = group[i];
        }
    }

    /* 逐组输出：组内各子路径顺序拼接，每条补首点闭合。 */
    {
        int baseOf[MAX_SUB];
        int b = 0;
        for (i = 0; i < nSub; ++i) {
            baseOf[i] = b;
            b += subCounts[i];
        }
        for (i = 0; i < nSub; ++i) {
            int before = written;
            if (group[i] != i) continue;   /* 只处理组长。 */
            for (j = 0; j < nSub; ++j) {
                int m;
                if (group[j] != i) continue;
                for (m = 0; m < subCounts[j]; ++m) {
                    if (out && written < maxPoints)
                        out[written] = pts[baseOf[j] + m];
                    ++written;
                }
                /* 闭合：补该子路径首点。 */
                if (subCounts[j] > 0) {
                    if (out && written < maxPoints)
                        out[written] = pts[baseOf[j]];
                    ++written;
                }
            }
            if (counts && groups < maxSubpaths)
                counts[groups] = written - before;
            ++groups;
        }
    }
    return written;
}

/* ==================== addText / addRegion（对标 QPainterPath） ==================== */

/** @brief 轮廓 sink 的上下文：把字形轮廓写进 XPainterPath。 */
typedef struct PainterPathTextSink
{
    XPainterPath* path;   /**< 目标路径（借用）。 */
    float offsetX;        /**< 当前字形原点 X。 */
    float offsetY;        /**< 当前字形原点 Y。 */
    bool wrote;           /**< 是否写入过任何元素。 */
} PainterPathTextSink;

static bool painterPathTextMoveTo(void* userData, float x, float y)
{
    PainterPathTextSink* s = (PainterPathTextSink*)userData;
    if (!s || !s->path) return false;
    s->wrote = true;
    return XPainterPath_moveTo(s->path, s->offsetX + x, s->offsetY - y);
}

static bool painterPathTextLineTo(void* userData, float x, float y)
{
    PainterPathTextSink* s = (PainterPathTextSink*)userData;
    if (!s || !s->path) return false;
    return XPainterPath_lineTo(s->path, s->offsetX + x, s->offsetY - y);
}

static bool painterPathTextQuadTo(void* userData, float cx, float cy,
                                  float x, float y)
{
    PainterPathTextSink* s = (PainterPathTextSink*)userData;
    if (!s || !s->path) return false;
    return XPainterPath_quadTo(s->path, s->offsetX + cx, s->offsetY - cy,
                               s->offsetX + x, s->offsetY - y);
}

static bool painterPathTextCubicTo(void* userData, float c1x, float c1y,
                                   float c2x, float c2y, float x, float y)
{
    PainterPathTextSink* s = (PainterPathTextSink*)userData;
    if (!s || !s->path) return false;
    return XPainterPath_cubicTo(s->path, s->offsetX + c1x, s->offsetY - c1y,
                                s->offsetX + c2x, s->offsetY - c2y,
                                s->offsetX + x, s->offsetY - y);
}

static bool painterPathTextClose(void* userData)
{
    PainterPathTextSink* s = (PainterPathTextSink*)userData;
    if (!s || !s->path) return false;
    return XPainterPath_closeSubpath(s->path);
}

/** @brief 从一个 UTF-8 串解出下一个码点（含字节数）。 */
static uint32_t painterPathNextCodepoint(const char** cursor)
{
    const unsigned char* p = (const unsigned char*)*cursor;
    uint32_t cp;
    int extra;
    int i;
    if (!p || *p == 0) return 0;
    if (p[0] < 0x80) {
        *cursor += 1;
        return p[0];
    } else if ((p[0] & 0xE0) == 0xC0) {
        cp = p[0] & 0x1F;
        extra = 1;
    } else if ((p[0] & 0xF0) == 0xE0) {
        cp = p[0] & 0x0F;
        extra = 2;
    } else if ((p[0] & 0xF8) == 0xF0) {
        cp = p[0] & 0x07;
        extra = 3;
    } else {
        *cursor += 1;
        return 0xFFFD;
    }
    for (i = 1; i <= extra; ++i) {
        if ((p[i] & 0xC0) != 0x80) {
            *cursor += 1;
            return 0xFFFD;
        }
        cp = (cp << 6) | (p[i] & 0x3F);
    }
    *cursor += (1 + extra);
    return cp;
}

bool XPainterPath_addText(XPainterPath* self, float x, float y,
                          const XFont* font, const char* utf8)
{
    const XFontFace* face;
    const char* cursor = utf8;
    PainterPathTextSink sink;
    float penX = x;
    float scale;
    int pxSize;
    if (!self || !font || !utf8 || utf8[0] == 0) return false;
    face = XFont_face(font);
    if (!face) return false;
    /* 必须先用 info 判定是否为轮廓 face（点阵 face 无轮廓可提取）；
     * 与 XPainter 内部 layout 的既有用法一致。 */
    {
        XFontFaceInfo faceInfo;
        XMemset(&faceInfo, 0, sizeof(faceInfo));
        {
            bool iok = XFontFace_info_base(face, font, &faceInfo);
            if (!iok || faceInfo.m_kind != XFontFace_Outline) return false;
        }
        pxSize = XFont_pixelSize(font);
        if (pxSize <= 0) pxSize = XFont_pointSize(font);
        if (pxSize <= 0) pxSize = 12;
        /* scale 只在 upem 可读时才有意义；upem==0 时走非 scaled 版本
         * （该版本从 XFont 自身取字号，不依赖 upem）。 */
        if (faceInfo.m_outline.unitsPerEm >= 1)
            scale = (float)pxSize / (float)faceInfo.m_outline.unitsPerEm;
        else
            scale = 0.0f;
    }
    sink.path = self;
    sink.offsetX = 0.0f;
    sink.offsetY = 0.0f;
    sink.wrote = false;
    {
        XFontOutlineSink outSink;
        outSink.userData = &sink;
        outSink.moveTo = painterPathTextMoveTo;
        outSink.lineTo = painterPathTextLineTo;
        outSink.quadTo = painterPathTextQuadTo;
        outSink.cubicTo = painterPathTextCubicTo;
        outSink.close = painterPathTextClose;
        while (cursor && *cursor) {
            uint32_t cp = painterPathNextCodepoint(&cursor);
            XFontOutlineGlyphMetrics metrics;
            if (cp == 0) break;
            XMemset(&metrics, 0, sizeof(metrics));
            sink.offsetX = penX;
            sink.offsetY = y;
            {
                bool loaded;
                if (scale > 0.0f)
                    loaded = XFontFace_loadOutlineGlyphScaled_base(
                        face, font, scale, cp, &metrics, &outSink);
                else
                    loaded = XFontFace_loadOutlineGlyph_base(
                        face, font, cp, &metrics, &outSink);
                if (loaded) {
                    /* 按字形 advance 推进笔位；advance 为 0（部分是
                     * 点阵/异常字形）时按半个字高兜底。 */
                    float adv = (float)metrics.advance;
                    if (adv <= 0.0f) adv = (float)pxSize * 0.5f;
                    penX += adv;
                } else {
                    /* 该字形无轮廓（空格或点阵字形）：仅推进笔位。 */
                    penX += (float)pxSize * 0.5f;
                }
            }
        }
    }
    return sink.wrote;
}

void XPainterPath_addRegion(XPainterPath* self, const XRegion* region)
{
    int i;
    if (!self || !region || !region->rects || region->count <= 0) return;
    for (i = 0; i < region->count; ++i) {
        XPainterPath_addRect(self, &region->rects[i]);
    }
}

float XPainterPath_length(const XPainterPath* self)
{
    XPointF* pts;
    int n;
    int i;
    double len = 0.0;
    if (!self || self->m_elementCount <= 0) return 0.0f;
    n = painterPathFlatten(self, NULL, 0, NULL, 0, false);
    if (n < 2) return 0.0f;
    pts = (XPointF*)XMalloc_System(sizeof(XPointF) * (size_t)n);
    if (!pts) return 0.0f;
    n = painterPathFlatten(self, pts, n, NULL, 0, false);
    for (i = 1; i < n; ++i) {
        double dx = pts[i].x - pts[i - 1].x;
        double dy = pts[i].y - pts[i - 1].y;
        len += sqrt(dx * dx + dy * dy);
    }
    XFree_System(pts);
    return (float)len;
}

float XPainterPath_percentAtLength(const XPainterPath* self, float t)
{
    float total = XPainterPath_length(self);
    if (total <= 0.0f) return 0.0f;
    if (t <= 0.0f) return 0.0f;
    if (t >= total) return 1.0f;
    return t / total;
}

void XPainterPath_pointAtPercent(const XPainterPath* self, float t,
                                 float* x, float* y)
{
    XPointF* pts;
    int n;
    int i;
    double target;
    double total = 0.0;
    if (x) *x = 0.0f;
    if (y) *y = 0.0f;
    if (!self || self->m_elementCount <= 0) return;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    n = painterPathFlatten(self, NULL, 0, NULL, 0, false);
    if (n < 2) return;
    pts = (XPointF*)XMalloc_System(sizeof(XPointF) * (size_t)n);
    if (!pts) return;
    n = painterPathFlatten(self, pts, n, NULL, 0, false);
    for (i = 1; i < n; ++i) {
        double dx = pts[i].x - pts[i - 1].x;
        double dy = pts[i].y - pts[i - 1].y;
        total += sqrt(dx * dx + dy * dy);
    }
    target = total * (double)t;
    total = 0.0;
    for (i = 1; i < n; ++i) {
        double dx = pts[i].x - pts[i - 1].x;
        double dy = pts[i].y - pts[i - 1].y;
        double seg = sqrt(dx * dx + dy * dy);
        if (total + seg >= target && seg > 0.0) {
            double r = (target - total) / seg;
            if (x) *x = (float)(pts[i - 1].x + dx * r);
            if (y) *y = (float)(pts[i - 1].y + dy * r);
            break;
        }
        total += seg;
        if (i == n - 1) {
            if (x) *x = pts[i].x;
            if (y) *y = pts[i].y;
        }
    }
    XFree_System(pts);
}

float XPainterPath_angleAtPercent(const XPainterPath* self, float t)
{
    float total = XPainterPath_length(self);
    float d = 0.01f;
    float x0;
    float y0;
    float x1;
    float y1;
    if (total <= 0.0f) return 0.0f;
    XPainterPath_pointAtPercent(self, t - d < 0.0f ? 0.0f : t - d, &x0, &y0);
    XPainterPath_pointAtPercent(self, t + d > 1.0f ? 1.0f : t + d, &x1, &y1);
    {
        double ang = atan2((double)(y1 - y0), (double)(x1 - x0));
        return (float)(ang * 180.0 / 3.14159265358979323846);
    }
}

float XPainterPath_slopeAtPercent(const XPainterPath* self, float t)
{
    float total = XPainterPath_length(self);
    float d = 0.01f;
    float x0;
    float y0;
    float x1;
    float y1;
    if (total <= 0.0f) return 0.0f;
    XPainterPath_pointAtPercent(self, t - d < 0.0f ? 0.0f : t - d, &x0, &y0);
    XPainterPath_pointAtPercent(self, t + d > 1.0f ? 1.0f : t + d, &x1, &y1);
    if (x1 == x0) return 0.0f;
    return (y1 - y0) / (x1 - x0);
}

/* ---- 元素访问 ---- */

bool XPainterPath_elementAt(const XPainterPath* self, int index,
                            XPainterPathElement* out)
{
    if (!self || !out || !self->m_elements) return false;
    if (index < 0 || index >= self->m_elementCount) return false;
    *out = self->m_elements[index];
    return true;
}

bool XPainterPath_setElementPositionAt(XPainterPath* self, int index,
                                       float x, float y)
{
    if (!self || !self->m_elements) return false;
    if (index < 0 || index >= self->m_elementCount) return false;
    self->m_elements[index].m_x1 = x;
    self->m_elements[index].m_y1 = y;
    return true;
}

/* ---- 命中测试 ---- */

bool XPainterPath_containsPoint(const XPainterPath* self, float x, float y)
{
    XPointF* pts;
    int n;
    int i;
    int j;
    int crossings = 0;
    if (!self || self->m_elementCount <= 0) return false;
    n = painterPathFlatten(self, NULL, 0, NULL, 0, false);
    if (n < 3) return false;
    pts = (XPointF*)XMalloc_System(sizeof(XPointF) * (size_t)n);
    if (!pts) return false;
    n = painterPathFlatten(self, pts, n, NULL, 0, false);
    /* 射线法（奇偶规则）。 */
    for (i = 0, j = n - 1; i < n; j = i++) {
        if (((pts[i].y > y) != (pts[j].y > y)) &&
            (x < (pts[j].x - pts[i].x) * (y - pts[i].y) /
                     (pts[j].y - pts[i].y) + pts[i].x))
            ++crossings;
    }
    XFree_System(pts);
    return (crossings & 1) != 0;
}

bool XPainterPath_intersectsRect(const XPainterPath* self, const XRect* rect)
{
    XPointF* pts;
    int n;
    int i;
    if (!self || !rect || self->m_elementCount <= 0) return false;
    n = painterPathFlatten(self, NULL, 0, NULL, 0, false);
    if (n < 1) return false;
    pts = (XPointF*)XMalloc_System(sizeof(XPointF) * (size_t)n);
    if (!pts) return false;
    n = painterPathFlatten(self, pts, n, NULL, 0, false);
    for (i = 0; i < n; ++i) {
        if (pts[i].x >= rect->x && pts[i].x <= rect->x + rect->width &&
            pts[i].y >= rect->y && pts[i].y <= rect->y + rect->height) {
            XFree_System(pts);
            return true;
        }
    }
    XFree_System(pts);
    /* 无顶点落入矩形时，用矩形中心做内部判定兜底。 */
    return XPainterPath_containsPoint(self,
        (float)(rect->x + rect->width / 2.0),
        (float)(rect->y + rect->height / 2.0));
}

bool XPainterPath_containsRect(const XPainterPath* self, const XRect* rect)
{
    if (!self || !rect) return false;
    return XPainterPath_containsPoint(self, (float)rect->x, (float)rect->y) &&
           XPainterPath_containsPoint(self, (float)(rect->x + rect->width),
                                      (float)rect->y) &&
           XPainterPath_containsPoint(self, (float)rect->x,
                                      (float)(rect->y + rect->height)) &&
           XPainterPath_containsPoint(self, (float)(rect->x + rect->width),
                                      (float)(rect->y + rect->height));
}


XPainterFillRule XPainterPath_fillRule(const XPainterPath* self)
{
    /* 未初始化/旧结构体的零值即 OddEvenFill，与 Qt 默认一致。 */
    if (!self || self->m_fillRule != XPainterFillRule_Winding)
        return XPainterFillRule_OddEven;
    return XPainterFillRule_Winding;
}

/**
 * @brief      三次贝塞尔单轴极值求解（对标 Qt
 *             qt_painterpath_bezier_extrema，qpainterpath.cpp:3300-3332
 *             的 computeBoundingRect 曲线分支）。
 * @details    B(t)=(1-t)³p0+3(1-t)²t·p1+3(1-t)t²·p2+t³p3，
 *             B'(t)=3[a·t²+b·t+c]，其中 a=-p0+3p1-3p2+p3、
 *             b=2(p0-2p1+p2)、c=p1-p0；落在 (0,1) 的实根即极值候选。
 * @param p0 起点坐标；p1/p2 控制点；p3 终点坐标。
 * @param outMin 输出该轴最小值（含端点）。
 * @param outMax 输出该轴最大值（含端点）。
 */
static void painterPathBezierExtrema(double p0, double p1, double p2,
                                     double p3, double* outMin,
                                     double* outMax)
{
    double a = -p0 + 3.0 * p1 - 3.0 * p2 + p3;
    double b = 2.0 * (p0 - 2.0 * p1 + p2);
    double c = p1 - p0;
    double roots[2];
    int rootCount = 0;
    int i;
    double v0 = p0;
    double v3 = p3;
    if (v0 < *outMin) *outMin = v0;
    if (v0 > *outMax) *outMax = v0;
    if (v3 < *outMin) *outMin = v3;
    if (v3 > *outMax) *outMax = v3;
    if (fabs(a) < 1e-12)
    {
        if (fabs(b) > 1e-12)
            roots[rootCount++] = -c / b;
    }
    else
    {
        double disc = b * b - 4.0 * a * c;
        if (disc >= 0.0)
        {
            double sq = sqrt(disc);
            roots[rootCount++] = (-b + sq) / (2.0 * a);
            roots[rootCount++] = (-b - sq) / (2.0 * a);
        }
    }
    for (i = 0; i < rootCount; ++i)
    {
        double t = roots[i];
        double mt;
        double v;
        if (!(t > 0.0 && t < 1.0)) continue;
        mt = 1.0 - t;
        v = mt * mt * mt * v0 + 3.0 * mt * mt * t * p1 +
            3.0 * mt * t * t * p2 + t * t * t * v3;
        if (v < *outMin) *outMin = v;
        if (v > *outMax) *outMax = v;
    }
}

void XPainterPath_boundingRect(const XPainterPath* self, XRectF* out)
{
    double minx;
    double maxx;
    double miny;
    double maxy;
    int i;
    if (!out) return;
    XRectF_init(out, 0.0f, 0.0f, 0.0f, 0.0f);
    if (!self || self->m_elementCount <= 0 || !self->m_elements) return;
    /* Qt 侧以首元素（MoveTo）为初值（qpainterpath.cpp:3300-3302）。 */
    minx = maxx = self->m_elements[0].m_x1;
    miny = maxy = self->m_elements[0].m_y1;
    for (i = 1; i < self->m_elementCount; ++i)
    {
        const XPainterPathElement* e = &self->m_elements[i];
        switch (e->m_type)
        {
            case XPainterPathElement_MoveTo:
            case XPainterPathElement_LineTo:
                if (e->m_x1 > maxx) maxx = e->m_x1;
                else if (e->m_x1 < minx) minx = e->m_x1;
                if (e->m_y1 > maxy) maxy = e->m_y1;
                else if (e->m_y1 < miny) miny = e->m_y1;
                break;
            case XPainterPathElement_CurveTo:
            {
                double cminx;
                double cmaxx;
                double cminy;
                double cmaxy;
                double curX;
                double curY;
                double c1x;
                double c1y;
                double c2x;
                double c2y;
                double ex;
                double ey;
                if (i + 2 >= self->m_elementCount) break;
                curX = self->m_elements[i - 1].m_x1;
                curY = self->m_elements[i - 1].m_y1;
                c1x = e->m_x1;
                c1y = e->m_y1;
                c2x = self->m_elements[i + 1].m_x1;
                c2y = self->m_elements[i + 1].m_y1;
                ex = self->m_elements[i + 2].m_x1;
                ey = self->m_elements[i + 2].m_y1;
                cminx = cmaxx = curX;
                cminy = cmaxy = curY;
                painterPathBezierExtrema(curX, c1x, c2x, ex, &cminx, &cmaxx);
                painterPathBezierExtrema(curY, c1y, c2y, ey, &cminy, &cmaxy);
                if (cminx < minx) minx = cminx;
                if (cmaxx > maxx) maxx = cmaxx;
                if (cminy < miny) miny = cminy;
                if (cmaxy > maxy) maxy = cmaxy;
                i += 2;
                break;
            }
            default:
                break;
        }
    }
    XRectF_init(out, (float)minx, (float)miny,
                (float)(maxx - minx), (float)(maxy - miny));
}

typedef struct PainterPathVertices
{
    float* xs;
    float* ys;
    int m_count;
    int m_capacity;
    bool m_heapStorage;
} PainterPathVertices;

static bool painterPathVerticesPush(PainterPathVertices* v, float x, float y)
{
    int newCapacity;
    float* nx;
    float* ny;
    if (!v) return false;
    if (v->m_count >= v->m_capacity)
    {
        newCapacity = v->m_capacity > 0 ? v->m_capacity * 2 : 64;
        if (v->m_heapStorage)
        {
            nx = (float*)XRealloc_Hybrid(
                v->xs, (size_t)newCapacity * sizeof(float));
            if (!nx) return false;
            /* 先提交 xs：realloc 可能已经释放旧地址；即使 ys 扩容
               失败，调用方也能沿着新 xs 指针统一释放现场。 */
            v->xs = nx;
            ny = (float*)XRealloc_Hybrid(
                v->ys, (size_t)newCapacity * sizeof(float));
            if (!ny) return false;
            v->ys = ny;
        }
        else
        {
            nx = (float*)XMalloc_Hybrid(
                (size_t)newCapacity * sizeof(float));
            if (!nx) return false;
            ny = (float*)XMalloc_Hybrid(
                (size_t)newCapacity * sizeof(float));
            if (!ny)
            {
                XFree_Hybrid(nx);
                return false;
            }
            if (v->m_count > 0)
            {
                XMemcpy(nx, v->xs, (size_t)v->m_count * sizeof(float));
                XMemcpy(ny, v->ys, (size_t)v->m_count * sizeof(float));
            }
            v->xs = nx;
            v->ys = ny;
            v->m_heapStorage = true;
        }
        v->m_capacity = newCapacity;
    }
    v->xs[v->m_count] = x;
    v->ys[v->m_count] = y;
    ++v->m_count;
    return true;
}

static void painterPathVerticesReset(PainterPathVertices* v)
{
    if (!v) return;
    v->m_count = 0;
}

static void painterPathVerticesFree(PainterPathVertices* v)
{
    if (!v) return;
    if (v->m_heapStorage)
    {
        XFree_Hybrid(v->xs);
        XFree_Hybrid(v->ys);
    }
    XMemset(v, 0, sizeof(*v));
}

static bool painterPathFlattenCubic(PainterPathVertices* v,
                                    float sx, float sy,
                                    float c1x, float c1y,
                                    float c2x, float c2y,
                                    float ex, float ey)
{
    int i;
    int segments = 4;
    float dx = ex - sx;
    float dy = ey - sy;
    float length = sqrtf(dx * dx + dy * dy);
    float flatness;
    float d1;
    float d2;

    /* Curves are already in device coordinates when they reach this helper.
       Choose the subdivision count from the control-point deviation so small
       text does not pay the cost of a 24-segment approximation. */
    if (length > 1.0e-5f)
    {
        d1 = fabsf((c1x - sx) * dy - (c1y - sy) * dx) / length;
        d2 = fabsf((c2x - sx) * dy - (c2y - sy) * dx) / length;
        flatness = d1 > d2 ? d1 : d2;
    }
    else
    {
        d1 = fabsf(c1x - sx) + fabsf(c1y - sy);
        d2 = fabsf(c2x - sx) + fabsf(c2y - sy);
        flatness = d1 > d2 ? d1 : d2;
    }
    /* At typical UI sizes a sub-pixel curve error is not observable.  Keep
       the small-font path to four/eight samples and reserve the denser
       approximation for genuinely large or strongly curved glyphs. */
    if (flatness > 1.5f) segments = 8;
    if (flatness > 5.0f) segments = 16;
    if (flatness > 16.0f) segments = 24;
    for (i = 1; i <= segments; ++i)
    {
        float t = (float)i / (float)segments;
        float inv = 1.0f - t;
        float x = inv*inv*inv*sx + 3.0f*inv*inv*t*c1x
                  + 3.0f*inv*t*t*c2x + t*t*t*ex;
        float y = inv*inv*inv*sy + 3.0f*inv*inv*t*c1y
                  + 3.0f*inv*t*t*c2y + t*t*t*ey;
        if (!painterPathVerticesPush(v, x, y)) return false;
    }
    return true;
}

static bool painterPathPointsEqual(float x1, float y1, float x2, float y2)
{
    return fabsf(x1 - x2) <= 1.0e-5f && fabsf(y1 - y2) <= 1.0e-5f;
}

/** @brief 复制一个已展平的子路径，供复合填充和延后描边使用。 */
static bool painterPathFillContourAppend(
    PainterPathFillContour** contours, int* count, int* capacity,
    const PainterPathVertices* vertices, bool closed)
{
    PainterPathFillContour* grown;
    float* xs;
    float* ys;
    int newCapacity;
    size_t bytes;
    if (!contours || !count || !capacity || !vertices ||
        vertices->m_count < 2)
        return true;
    if (*count >= *capacity)
    {
        newCapacity = *capacity > 0 ? *capacity * 2 : 8;
        if (newCapacity <= *capacity ||
            (size_t)newCapacity > ((size_t)-1) / sizeof(**contours))
            return false;
        grown = (PainterPathFillContour*)XRealloc_Hybrid(
            *contours, (size_t)newCapacity * sizeof(**contours));
        if (!grown)
            return false;
        *contours = grown;
        *capacity = newCapacity;
    }
    if ((size_t)vertices->m_count > ((size_t)-1) / sizeof(float))
        return false;
    bytes = (size_t)vertices->m_count * sizeof(float);
    xs = (float*)XMalloc_Hybrid(bytes);
    ys = (float*)XMalloc_Hybrid(bytes);
    if (!xs || !ys)
    {
        XFree_Hybrid(xs);
        XFree_Hybrid(ys);
        return false;
    }
    XMemcpy(xs, vertices->xs, bytes);
    XMemcpy(ys, vertices->ys, bytes);
    (*contours)[*count].m_xs = xs;
    (*contours)[*count].m_ys = ys;
    (*contours)[*count].m_count = vertices->m_count;
    (*contours)[*count].m_closed = closed;
    ++*count;
    return true;
}

/** @brief 释放路径复合填充的子路径副本。 */
static void painterPathFillContoursFree(PainterPathFillContour** contours,
                                        int* count, int* capacity)
{
    int i;
    if (!contours || !*contours)
        return;
    for (i = 0; count && i < *count; ++i)
    {
        XFree_Hybrid((*contours)[i].m_xs);
        XFree_Hybrid((*contours)[i].m_ys);
    }
    XFree_Hybrid(*contours);
    *contours = NULL;
    if (count) *count = 0;
    if (capacity) *capacity = 0;
}

/**
 * @brief      把 XPainterPath 展平为复合填充子路径（不绘制、不改状态）。
 * @details    从 painterPathDraw 的遍历逻辑抽取：quad/cubic 曲线按现有
 *             展平策略折线化，moveTo 隐式结束前一子路径，闭合子路径
 *             去重末点。fill、stroke 与 GPU 字形光栅共用该入口，保证
 *             软件路径与 GPU 路径看到同一几何。
 * @param      path 源路径对象。
 * @param      offsetX/offsetY 附加平移（用户 → 局部坐标）。
 * @param      outContours/outCount/outCapacity 输出子路径数组（调用方经
 *             painterPathFillContoursFree 释放）。
 * @return     成功返回 true（含空路径）；内存分配失败返回 false 并清理。
 */
static bool painterPathBuildContours(const XPainterPath* path, float offsetX,
                                     float offsetY,
                                     PainterPathFillContour** outContours,
                                     int* outCount, int* outCapacity)
{
    PainterPathVertices v;
    float stackXs[XPAINTER_PATH_STACK_POINTS];
    float stackYs[XPAINTER_PATH_STACK_POINTS];
    int i;
    bool closed = false;
    float px;
    float py;
    if (!path || path->m_elementCount == 0) return true;
    v.xs = stackXs;
    v.ys = stackYs;
    v.m_count = 0;
    v.m_capacity = XPAINTER_PATH_STACK_POINTS;
    v.m_heapStorage = false;
    for (i = 0; i < path->m_elementCount; ++i)
    {
        const XPainterPathElement* e = &path->m_elements[i];
        switch (e->m_type)
        {
            case XPainterPathElement_MoveTo:
                if (!painterPathFillContourAppend(outContours, outCount,
                                                  outCapacity, &v, closed))
                    goto fail;
                /* Qt moveTo() 隐式结束前一子路径；新子路径不能复用旧顶点，
                   否则填充/描边会在两个几何体之间产生虚假连接。 */
                painterPathVerticesReset(&v);
                if (!painterPathVerticesPush(&v, e->m_x1 + offsetX,
                                             e->m_y1 + offsetY)) goto fail;
                closed = false;
                break;
            case XPainterPathElement_LineTo:
                if (!painterPathVerticesPush(&v, e->m_x1 + offsetX,
                                             e->m_y1 + offsetY)) goto fail;
                if (v.m_count >= 2 && painterPathPointsEqual(
                        v.xs[v.m_count - 1], v.ys[v.m_count - 1],
                        v.xs[0], v.ys[0]))
                    closed = true;
                break;
            case XPainterPathElement_CurveTo:
                if (v.m_count < 1 || i + 2 >= path->m_elementCount ||
                    path->m_elements[i + 1].m_type !=
                        XPainterPathElement_CurveToData ||
                    path->m_elements[i + 2].m_type !=
                        XPainterPathElement_CurveToData)
                    goto fail;
                px = v.xs[v.m_count - 1];
                py = v.ys[v.m_count - 1];
                if (!painterPathFlattenCubic(
                    &v, px, py, e->m_x1 + offsetX, e->m_y1 + offsetY,
                        path->m_elements[i + 1].m_x1 + offsetX,
                        path->m_elements[i + 1].m_y1 + offsetY,
                        path->m_elements[i + 2].m_x1 + offsetX,
                        path->m_elements[i + 2].m_y1 + offsetY))
                    goto fail;
                if (v.m_count >= 2 && painterPathPointsEqual(
                        v.xs[v.m_count - 1], v.ys[v.m_count - 1],
                        v.xs[0], v.ys[0]))
                    closed = true;
                i += 2;
                break;
            case XPainterPathElement_CurveToData:
                /* CurveToData 只能作为前一 CurveTo 的第二、第三元素出现。 */
                goto fail;
            default:
                break;
        }
    }
    if (!painterPathFillContourAppend(outContours, outCount, outCapacity,
                                      &v, closed))
        goto fail;
    painterPathVerticesFree(&v);
    return true;
fail:
    painterPathFillContoursFree(outContours, outCount, outCapacity);
    painterPathVerticesFree(&v);
    return false;
}

#if XPLATFORMINTEGRATION_ON && XGPU_ON && XFONT_OUTLINE_ON && XPAINTER_PATH_ON
/**
 * @brief      outline 字形 GPU 快速路径：CPU 光栅字形覆盖 → alpha 上传。
 * @details    与用户确认方案一致：字形轮廓经 XFont provider 输出后按
 *             软件路径同一扫描线算法光栅化为 8 位 alpha 覆盖图，再经
 *             XGpuRenderBackend_drawAlphaBitmap 以文本颜色绘制（与位图
 *             字体共用该 GPU 通道）。变换仅支持单位/纯平移，复杂裁剪、
 *             合成模式与轮廓加载失败时返回 false，由调用方整帧降级。
 * @param      outMetrics 可选；回传字形度量（advance 供调用方排布）。
 * @return     true 字形已提交 GPU（或空白字形无覆盖）；false 需降级软件。
 */
static bool painterGpuDrawOutlineGlyph(XPainter* self, int x, int baselineY,
                                       uint32_t cp, uint32_t color, float scale,
                                       XFontOutlineGlyphMetrics* outMetrics)
{
    XFontOutlineGlyphMetrics metrics;
    const XFontFace* face;
    const XPainterPath* glyphPath = NULL;
    XPainterPath localPath;
    bool localPathValid = false;
#if XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
    PainterOutlinePathCacheEntry* cached = NULL;
#endif /* XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0 */
    PainterPathFillContour* contours = NULL;
    int contourCount = 0;
    int contourCapacity = 0;
    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
    bool haveBounds = false;
    int left;
    int top;
    int width;
    int height;
    int c;
    int i;
    uint8_t* alpha = NULL;
    uint64_t glyphKey;
    bool atlasCached;
    bool glyphAntialias;
    bool italicShear;
    bool ok;
    bool geometryReady = false;
#if XFONT_GLYPH_ALPHA_CACHE_ON && XFONT_GLYPH_ALPHA_CACHE_ENTRIES > 0 && \
    XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
    /* [2026-11-23 性能] GPU 轮廓字形复用 SW 侧的字形灰度图缓存：
       原实现每帧都重走「字库解码 → 路径展平 → 计算包围盒」，
       1000x700 文本页实测 FreeType charstring 解释 + 曲线展平占
       paint 的 ~40%（sampler: cf2_interpT2CharString 9.7% /
       FT_MulFix 5.9% / cf2_glyphpath_* ~14% / painterPathFlattenCubic
       3.4%），VK 整帧因此比软件慢。缓存命中后只需度量/位图矩形，
       连 contours 都不建；未命中时照旧光栅化并把**原始覆盖**存回
       缓存（对比曲线仍在 GPU 侧烘入上传数据，缓存与 SW 侧同义）。 */
    const PainterGlyphAlphaCacheEntry* alphaEntry = NULL;
    uint32_t alphaCacheKey = 0u;
#endif
    if (!self || !self->m_gpuActive || !self->m_gpuBackend ||
        !(scale > 0.0f) || !isfinite(scale))
        return false;
    /* 字形抗锯齿由 TextAntialiasing 渲染提示驱动（与点阵路径一致）。 */
    glyphAntialias = painter8x16CanAntialias(self);
    /* 合成斜体烘进轮廓（改变覆盖内容）：键 flags 与构建路径共用判定。 */
    italicShear = XFont_italic(&self->m_state.m_font);
    if (self->m_state.m_compositionMode != XPainterCompositionMode_Source &&
        self->m_state.m_compositionMode != XPainterCompositionMode_SourceOver)
        return false;
    painterGpuBatchFlush(); /* 批量：待定批先回 FBO，再设字形裁剪。 */
    if (!painterGpuApplyStateClip(self))
        return false;
    face = XFont_face(&self->m_state.m_font);
    if (!face) return false;
    XMemset(&metrics, 0, sizeof(metrics));
#if XFONT_GLYPH_ALPHA_CACHE_ON && XFONT_GLYPH_ALPHA_CACHE_ENTRIES > 0 && \
    XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
    /* 灰度图缓存命中：度量与位图矩形直接可得，跳过字库解码/路径
       展平/包围盒（稳态每帧的最大 CPU 省项）。键与 SW 侧同口径
       （gridFit 在本路径恒 false，见下方构建注释）。 */
    if (face->m_family && face->m_family[0])
    {
        alphaCacheKey = painterOutlineCacheKey(
            scale, italicShear, false,
            painterBoldTierForWeight(XFont_weight(&self->m_state.m_font)),
            painterGlyphHintTier(face, scale));
        alphaEntry = painterGlyphAlphaCacheFind(face, cp, alphaCacheKey,
                                                0, 0);
        if (alphaEntry)
        {
            metrics = alphaEntry->m_metrics;
            left = alphaEntry->m_left;
            top = alphaEntry->m_top;
            width = alphaEntry->m_width;
            height = alphaEntry->m_height;
            geometryReady = true;
        }
    }
#endif /* 灰度图缓存 */
    if (!geometryReady)
    {
#if XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
    /* 缓存条目以 (0,0) 为基线原点，正合字形局部光栅化需要。 */
    if (face->m_family && face->m_family[0])
        cached = painterOutlineCacheLoad(face, &self->m_state.m_font, cp,
                                         scale);
    if (cached)
    {
        metrics = cached->m_metrics;
        glyphPath = &cached->m_path;
    }
#endif /* XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0 */
    if (!glyphPath)
    {
        /* GPU glyph raster keeps bitwise identical geometry: grid-fit
           (XFONT_TEXT_GRIDFIT) is a SW-AA text-only knob, always false
           on this build path (as in the path cache build). */
        if (!painterOutlineBuildPath(face, &self->m_state.m_font, cp, scale,
                                     0.0f, 0.0f, &localPath, &metrics,
                                     italicShear
                                         ? XPAINTER_SYNTHETIC_ITALIC_SHEAR
                                         : 0.0f,
                                     false))
            return false;
        glyphPath = &localPath;
        localPathValid = true;
    }
    /* 度量必须在任何早退（空白字形/尺寸非法）之前回传——与旧实现在
       contour 构建前的回传点同序。 */
    if (outMetrics) *outMetrics = metrics;
    ok = painterPathBuildContours(glyphPath, 0.0f, 0.0f, &contours,
                                  &contourCount, &contourCapacity);
    if (localPathValid)
        XPainterPath_deinit(&localPath);
    if (!ok) return false;
    if (contourCount <= 0)
    {
        /* 空白字形（空格等）：入灰度图缓存（1x1 零覆盖 + 真实度量），
           否则可构建性判定每帧都要重走字库解码。 */
#if XFONT_GLYPH_ALPHA_CACHE_ON && XFONT_GLYPH_ALPHA_CACHE_ENTRIES > 0 &&     XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
        if (alphaCacheKey != 0u && !alphaEntry && face->m_family &&
            face->m_family[0])
        {
            static const uint8_t zeroCoverage = 0u;
            PainterGlyphAlphaCacheEntry* slot = painterGlyphAlphaCacheSlot();
            if (slot)
                painterGlyphAlphaCacheStore(slot, face, cp, alphaCacheKey,
                                            &metrics, 0, 0, 0, 0, 1, 1,
                                            &zeroCoverage);
        }
#endif
        return true; /* 空白字形：无覆盖，advance 已回传。 */
    }
    for (c = 0; c < contourCount; ++c)
    {
        const PainterPathFillContour* contour = &contours[c];
        for (i = 0; i < contour->m_count; ++i)
        {
            float xValue = contour->m_xs[i];
            float yValue = contour->m_ys[i];
            if (!haveBounds)
            {
                minX = maxX = xValue;
                minY = maxY = yValue;
                haveBounds = true;
            }
            else
            {
                if (xValue < minX) minX = xValue;
                if (xValue > maxX) maxX = xValue;
                if (yValue < minY) minY = yValue;
                if (yValue > maxY) maxY = yValue;
            }
        }
    }
    if (!haveBounds)
    {
        painterPathFillContoursFree(&contours, &contourCount,
                                    &contourCapacity);
        return true;
    }
    left = painter8x16FloorInt(minX);
    top = painter8x16FloorInt(minY);
    width = painter8x16CeilInt(maxX) - left;
    height = painter8x16CeilInt(maxY) - top;
    if (width <= 0 || height <= 0)
    {
        painterPathFillContoursFree(&contours, &contourCount,
                                    &contourCapacity);
        return true;
    }
    if ((size_t)width > SIZE_MAX / (size_t)height)
    {
        painterPathFillContoursFree(&contours, &contourCount,
                                    &contourCapacity);
        return false;
    }
    } /* !geometryReady */
    if (outMetrics) *outMetrics = metrics;
    if (width <= 0 || height <= 0) return true;
    /* 图集命中：覆盖图已在 GPU，跳过 CPU 光栅化（alpha 传 NULL）。
       AA 与斜体都在 flags 通道（斜切改变覆盖内容，与
       painterOutlineCacheKey 的 italic 位同口径）。 */
    glyphKey = painterGpuGlyphKey(face, cp, scale,
                                  painterGpuGlyphFlags(glyphAntialias,
                                                       italicShear,
                                                       self->m_state
                                                           .m_devicePixelRatio),
                                  XFont_weight(&self->m_state.m_font));
    if (xpainter_glyph_hash_requested() &&
        xpainter_glyph_memo_get(self->m_gpuBackend, glyphKey,
                                width, height))
    {
        /* 备忘命中：跳过 contains 线性扫（atlas 段不计）。 */
        atlasCached = true;
    }
    else
    {
        uint64_t profAtlasT0 = xpainter_prof_requested()
                                   ? xpainter_prof_now_ns() : 0;
        atlasCached = XGpuRenderBackend_glyphAtlasContains(
            self->m_gpuBackend, glyphKey, width, height);
        if (xpainter_prof_requested())
        {
            g_xpainterProf.m_atlasNs += xpainter_prof_now_ns() - profAtlasT0;
            ++g_xpainterProf.m_atlasCount;
        }
        if (atlasCached && xpainter_glyph_hash_requested())
            xpainter_glyph_memo_put(self->m_gpuBackend, glyphKey,
                                    width, height);
    }
    alpha = NULL;
    if (!atlasCached)
    {
        bool fromCache = false;
#if XFONT_GLYPH_ALPHA_CACHE_ON && XFONT_GLYPH_ALPHA_CACHE_ENTRIES > 0 && \
    XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
        /* 灰度图缓存命中但图集未命中（首帧/图集重置后）：直接复用
           缓存位图，不再重走轮廓光栅。缓存里是**原始覆盖**（未经对比
           曲线），与 SW 混合端同义——曲线仍在本路下方的上传前施加。 */
        if (alphaEntry && alphaEntry->m_alpha)
        {
            alpha = (uint8_t*)XMalloc_System((size_t)width * (size_t)height);
            if (!alpha)
            {
                painterPathFillContoursFree(&contours, &contourCount,
                                            &contourCapacity);
                return false;
            }
            XMemcpy(alpha, alphaEntry->m_alpha,
                    (size_t)width * (size_t)height);
            fromCache = true;
        }
#endif
        if (!fromCache)
        {
            alpha = (uint8_t*)XMalloc_System((size_t)width *
                                             (size_t)height);
            if (!alpha)
            {
                painterPathFillContoursFree(&contours, &contourCount,
                                            &contourCapacity);
                return false;
            }
            XMemset(alpha, 0, (size_t)width * (size_t)height);
            /* GPU 图集未命中的 CPU 光栅点同走 smooth 光栅化器；非 AA 文本
               （glyphAntialias=false）保持二值口径（键 flags bit0 语义
               不变，≥128 记 255）。FT 是唯一字形光栅化器——旧扫描线回退
               分支已随 XFONT_FT_RASTER 门移除。 */
            ok = painterGlyphFtCoverage(contours, contourCount,
                                        -(float)left, -(float)top,
                                        alpha, width, height, !glyphAntialias);
            if (!ok)
            {
                XFree_System(alpha);
                painterPathFillContoursFree(&contours, &contourCount,
                                            &contourCapacity);
                return false;
            }
#if XFONT_GLYPH_ALPHA_CACHE_ON && XFONT_GLYPH_ALPHA_CACHE_ENTRIES > 0 && \
    XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
            /* 首次光栅化结果**原始覆盖**存回 SW 侧灰度图缓存（曲线
               在下行施加；缓存语义与 SW 端一致）。几何/度量同存，
               下一帧起命中即可完全跳过字库解码与路径展平。 */
            if (!alphaEntry && alphaCacheKey != 0u)
            {
                PainterGlyphAlphaCacheEntry* slot =
                    painterGlyphAlphaCacheSlot();
                if (slot)
                    painterGlyphAlphaCacheStore(
                        slot, face, cp, alphaCacheKey, &metrics, 0, 0,
                        left, top, width, height, alpha);
            }
#endif
        }
        /* 文本对比曲线（与 SW 混合端同曲线，见
           painterApplyTextContrastToCoverage 注）：图集条目存的就是
           施加后的覆盖 ⇒ 命中图集时无需再处理（键含 dpr 档位）。 */
        painterApplyTextContrastToCoverage(alpha, width, height,
                                           self->m_state.m_devicePixelRatio);
    }
    painterPathFillContoursFree(&contours, &contourCount, &contourCapacity);
    ok = XGpuRenderBackend_drawGlyphAlpha(
        self->m_gpuBackend, glyphKey, width, height, alpha, width,
        x + left, baselineY + top, color, self->m_state.m_opacity,
        self->m_state.m_compositionMode ==
            XPainterCompositionMode_SourceOver);
    if (!ok)
    {
        /* 备忘自愈（同点阵路径）：失败时删槽；alpha==NULL 即条目缺失
           实证，同时推进图集代次批量作废全表（见点阵路径注）。 */
        if (!alpha)
            xpainter_glyph_memo_invalidate_all();
        xpainter_glyph_memo_drop(self->m_gpuBackend, glyphKey,
                                 width, height);
    }
    if (alpha) XFree_System(alpha);
    return ok;
}
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON && XFONT_OUTLINE_ON && XPAINTER_PATH_ON */

#if XPLATFORMINTEGRATION_ON && XGPU_ON && XPAINTER_CLIP_ON && XPAINTER_PATH_ON
static bool painterPathDraw(XPainter* self, const XPainterPath* path,
                            bool fill, bool stroke, float offsetX,
                            float offsetY);

/** @brief 路径绘制局部提交参数（逻辑路径 + 填充/描边标志）。 */
typedef struct PainterGpuPathArgs
{
    const XPainterPath* m_path;   /**< 路径对象（借用，重入期间有效）。 */
    bool m_fill;                  /**< 是否填充内部。 */
    bool m_stroke;                /**< 是否描边轮廓。 */
} PainterGpuPathArgs;

/** @brief 路径绘制局部提交回调：重入软件实现（m_gpuActive 已关闭）。 */
static void painterGpuPathCommand(XPainter* self, void* userData)
{
    const PainterGpuPathArgs* args = (const PainterGpuPathArgs*)userData;
    painterPathDraw(self, args->m_path, args->m_fill, args->m_stroke,
                    0.0f, 0.0f);
}
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON && XPAINTER_CLIP_ON && XPAINTER_PATH_ON */

/* ========== 几何描边器（P1-B3） ==========
 * 对标 Qt QStroker 的简化实现：把已展平的路径折线按设备笔宽向两侧
 * 偏移生成描边多边形（分段平行四边形 + 拐角补片 + 端帽片），再交由
 * 既有扫描填充管线（painterScanFillDevice）出像素——AA 覆盖/硬边扫
 * 描/透明度/合成模式/裁剪/GPU 局部提交全部自动获得，不新写混合器。
 * 简化点（相对 QStroker）：
 *   - 曲线已由路径展平器变成折线，此处只处理线段；
 *   - 180° 折返（平分线退化）按 QStroker 折返生成圆帽的语义补半圆
 *     扇区（Round/Bevel/Miter 拐角样式一律圆弧）；
 *   - miter limit 取 XPainter 状态值（对标 QPen::miterLimit，默认 2、
 *     下限 1），超限回退 Bevel。 */

/** @brief 单个描边多边形片顶点上限（四边形裁剪两次 ≤6 顶点，
 *         圆弧扇区 ≤12 顶点，24 留余量）。 */
#define XPAINTER_STROKE_POLY_MAX 24
/** @brief MiterJoin 斜接上限的回退默认值（对标 QPen::miterLimit 默认 2，
 *         单位为笔宽倍数；miter 长度/笔宽 超过该值回退 Bevel）。
 *         实际阈值优先取 XPainter 状态（XPainter_setMiterLimit），仅当
 *         笔样式状态未编译时使用本常量。 */
#define XPAINTER_STROKE_MITER_LIMIT 2.0f

/** @brief 描边多边形片（设备坐标凸多边形）。 */
typedef struct PainterStrokePoly
{
    float m_xs[XPAINTER_STROKE_POLY_MAX];
    float m_ys[XPAINTER_STROKE_POLY_MAX];
    int m_n;
} PainterStrokePoly;

/** @brief 子路径内一段折线（设备坐标；法线已乘半宽）。 */
typedef struct PainterStrokeSeg
{
    float m_x0;
    float m_y0;
    float m_dx;
    float m_dy;
    float m_nx;
    float m_ny;
    float m_len;
} PainterStrokeSeg;

/** @brief 构造一段的垂直偏移四边形（对接边过端点，帽/拐角后续处理）。 */
static void painterStrokePolyQuad(PainterStrokePoly* poly,
                                  float x0, float y0, float x1, float y1,
                                  float nx, float ny)
{
    poly->m_n = 4;
    poly->m_xs[0] = x0 + nx; poly->m_ys[0] = y0 + ny;
    poly->m_xs[1] = x1 + nx; poly->m_ys[1] = y1 + ny;
    poly->m_xs[2] = x1 - nx; poly->m_ys[2] = y1 - ny;
    poly->m_xs[3] = x0 - nx; poly->m_ys[3] = y0 - ny;
}

/**
 * @brief      Sutherland–Hodgman 单平面凸多边形裁剪。
 * @details    沿拐角平分线把相邻两段的偏移四边形裁开：内侧互相重叠的
 *             楔形被去除（半透明描边不会双重混色），外侧留出的楔形由
 *             join 补片精确填补（Bevel 三角/Miter 四边形/Round 扇区），
 *             所有片恰好铺满描边区域，仅在共享边上相邻。
 */
static void painterStrokePolyClip(PainterStrokePoly* poly,
                                  float ax, float ay,
                                  float bx, float by, int wantSide)
{
    float outX[XPAINTER_STROKE_POLY_MAX + 1];
    float outY[XPAINTER_STROKE_POLY_MAX + 1];
    float dx = bx - ax;
    float dy = by - ay;
    int m = 0;
    int i;
    for (i = 0; i < poly->m_n; ++i)
    {
        int k = (i + 1) % poly->m_n;
        float px = poly->m_xs[i];
        float py = poly->m_ys[i];
        float qx = poly->m_xs[k];
        float qy = poly->m_ys[k];
        float sp = dx * (py - ay) - dy * (px - ax);
        float sq = dx * (qy - ay) - dy * (qx - ax);
        bool pin = (sp * (float)wantSide >= 0.0f);
        bool qin = (sq * (float)wantSide >= 0.0f);
        if (pin && m <= XPAINTER_STROKE_POLY_MAX)
        {
            outX[m] = px; outY[m] = py; ++m;
        }
        if (pin != qin && fabsf(sp - sq) > 1.0e-12f &&
            m <= XPAINTER_STROKE_POLY_MAX)
        {
            float t = sp / (sp - sq);
            outX[m] = px + t * (qx - px);
            outY[m] = py + t * (qy - py);
            ++m;
        }
    }
    if (m > XPAINTER_STROKE_POLY_MAX) m = XPAINTER_STROKE_POLY_MAX;
    poly->m_n = m;
    for (i = 0; i < m; ++i)
    {
        poly->m_xs[i] = outX[i];
        poly->m_ys[i] = outY[i];
    }
}

/**
 * @brief      把一个描边片逆映射回用户坐标并交由扫描填充管线。
 * @details    painterScanFillDevice 内部完成用户→设备映射与
 *             AA/硬边/GPU 分支，因此这里传用户坐标即可；透明度/
 *             合成模式/裁剪由该管线统一施加（对标把描边多边形喂给
 *             QRasterPaintEngine 填充通道的做法）。
 */
static bool painterStrokeEmit(XPainter* self, const PainterStrokePoly* poly,
                              const XImageTransform* inverse, uint32_t color)
{
    float uxs[XPAINTER_STROKE_POLY_MAX];
    float uys[XPAINTER_STROKE_POLY_MAX];
    int i;
    if (poly->m_n < 3) return true; /* 裁剪退化为线/点：无可见覆盖。 */
    for (i = 0; i < poly->m_n; ++i)
        if (!painterMapPoint(inverse, poly->m_xs[i], poly->m_ys[i],
                             &uxs[i], &uys[i]))
            return false;
    return painterScanFillDevice(self, poly->m_n, uxs, uys, color, false,
                                 XPainterFillRule_Winding);
}

/**
 * @brief      端帽片：对标 QPen CapStyle。
 * @param dirx/diry 帽向外延伸方向（起点帽为 -方向，终点帽为 +方向）。
 *             FlatCap 不延伸（无片）；SquareCap 延伸半宽（对标 Qt 方帽
 *             矩形）；RoundCap 半圆扇区（8 段近似，DotLine+RoundCap
 *             即得圆点，与 Qt 虚线端点加帽行为一致）。
 */
static bool painterStrokeCap(XPainter* self, float vx, float vy,
                             float dirx, float diry, float hw,
                             int cap, const XImageTransform* inverse,
                             uint32_t color)
{
    PainterStrokePoly poly;
    float nx = -diry * hw;
    float ny = dirx * hw;
    int i;
    if (cap == (int)XPainterPenCapStyle_FlatCap)
        return true; /* 平头：对接边即边界，不延伸。 */
    if (cap == (int)XPainterPenCapStyle_RoundCap)
    {
        float base = atan2f(ny, nx);
        poly.m_n = 0;
        for (i = 0; i <= 8; ++i)
        {
            float ang = base - 3.14159265358979f * (float)i / 8.0f;
            poly.m_xs[poly.m_n] = vx + cosf(ang) * hw;
            poly.m_ys[poly.m_n] = vy + sinf(ang) * hw;
            ++poly.m_n;
        }
        return painterStrokeEmit(self, &poly, inverse, color);
    }
    /* SquareCap：沿方向延伸半宽的矩形。 */
    poly.m_n = 4;
    poly.m_xs[0] = vx + nx;      poly.m_ys[0] = vy + ny;
    poly.m_xs[1] = vx - nx;      poly.m_ys[1] = vy - ny;
    poly.m_xs[2] = vx - nx + dirx * hw; poly.m_ys[2] = vy - ny + diry * hw;
    poly.m_xs[3] = vx + nx + dirx * hw; poly.m_ys[3] = vy + ny + diry * hw;
    return painterStrokeEmit(self, &poly, inverse, color);
}

/**
 * @brief      描边一条子折线（设备坐标）：偏移四边形 + 拐角补片 + 端帽。
 * @param closed 闭合子路径：首尾顶点处也生成 join，不生成端帽（对标
 *             Qt 对 closed subpath 的处理）。
 */
static bool painterStrokeSubPoly(XPainter* self, const float* px,
                                 const float* py, int count, bool closed,
                                 float hw, int cap, int join,
                                 float miterLimit,
                                 const XImageTransform* inverse,
                                 uint32_t color)
{
    PainterStrokeSeg* segs;
    PainterStrokePoly* polys;
    int segTotal = closed ? count : count - 1;
    int segCount = 0;
    int joinCount;
    int i;
    bool ok = true;
    if (count < 2 || segTotal < 1) return true;
    segs = (PainterStrokeSeg*)XMalloc_Hybrid(
        (size_t)segTotal * sizeof(*segs));
    polys = (PainterStrokePoly*)XMalloc_Hybrid(
        (size_t)segTotal * sizeof(*polys));
    if (!segs || !polys)
    {
        XFree_Hybrid(segs);
        XFree_Hybrid(polys);
        return false;
    }
    for (i = 0; i < segTotal; ++i)
    {
        int j = (i + 1) % count;
        float dx = px[j] - px[i];
        float dy = py[j] - py[i];
        float len = sqrtf(dx * dx + dy * dy);
        PainterStrokeSeg* seg;
        if (len < 1.0e-6f) continue; /* 零长度段不参与描边几何。 */
        seg = &segs[segCount++];
        seg->m_x0 = px[i];
        seg->m_y0 = py[i];
        seg->m_dx = dx / len;
        seg->m_dy = dy / len;
        seg->m_len = len;
        seg->m_nx = -dy / len * hw;
        seg->m_ny = dx / len * hw;
    }
    if (segCount == 0)
    {
        XFree_Hybrid(segs);
        XFree_Hybrid(polys);
        return true;
    }
    for (i = 0; i < segCount; ++i)
        painterStrokePolyQuad(&polys[i], segs[i].m_x0, segs[i].m_y0,
                              segs[i].m_x0 + segs[i].m_dx * segs[i].m_len,
                              segs[i].m_y0 + segs[i].m_dy * segs[i].m_len,
                              segs[i].m_nx, segs[i].m_ny);
    /* 拐角：沿角平分线（半宽法线之和方向）裁开相邻四边形，再补外楔。
       前段保叉积 + 侧、后段保 - 侧（对左右转通用，代数可证）。 */
    joinCount = closed ? segCount : segCount - 1;
    for (i = 0; i < joinCount && ok; ++i)
    {
        int next = (i + 1) % segCount;
        PainterStrokeSeg* a = &segs[i];
        PainterStrokeSeg* b = &segs[next];
        float vx = a->m_x0 + a->m_dx * a->m_len;
        float vy = a->m_y0 + a->m_dy * a->m_len;
        float bdx = a->m_nx + b->m_nx;
        float bdy = a->m_ny + b->m_ny;
        float cosTheta = a->m_dx * b->m_dx + a->m_dy * b->m_dy;
        float denom = 1.0f + cosTheta;
        float side;
        if (fabsf(bdx) + fabsf(bdy) < hw * 1.0e-4f)
        {
            /* 180° 折返（平分线退化）：对标 QStroker 折返拐角生成圆帽
               的语义，Round/Bevel/Miter 一律在顶点补半圆扇区。扇区圆心
               为拐角顶点，两端点为折返转向下的外侧偏移点 side*a_n 与
               side*b_n（折返时二者反径向，|delta|=π），扫向由转向决定
               ——与下方 RoundJoin 同一套 side 口径，保证半圆落在折返
               「外」侧（来向段行进方向一侧，即转向的圆帽位置），与两
               侧偏移四边形恰好铺满折返处描边区域。零长度段已在建段时
               跳过，不会进入本分支。 */
            PainterStrokePoly piece;
            float foldSide = (a->m_dx * b->m_dy - a->m_dy * b->m_dx > 0.0f)
                                 ? -1.0f : 1.0f;
            float base = atan2f(foldSide * a->m_ny, foldSide * a->m_nx);
            float delta = atan2f(foldSide * b->m_ny, foldSide * b->m_nx)
                          - base;
            int s;
            while (delta > 3.14159265358979f) delta -= 6.28318530717959f;
            while (delta < -3.14159265358979f) delta += 6.28318530717959f;
            piece.m_n = 0;
            piece.m_xs[piece.m_n] = vx;
            piece.m_ys[piece.m_n] = vy;
            ++piece.m_n;
            for (s = 0; s <= 8; ++s)
            {
                float ang = base + delta * (float)s / 8.0f;
                piece.m_xs[piece.m_n] = vx + cosf(ang) * hw;
                piece.m_ys[piece.m_n] = vy + sinf(ang) * hw;
                ++piece.m_n;
            }
            ok = painterStrokeEmit(self, &piece, inverse, color);
            continue;
        }
        painterStrokePolyClip(&polys[i], vx, vy, vx + bdx, vy + bdy, +1);
        painterStrokePolyClip(&polys[next], vx, vy, vx + bdx, vy + bdy, -1);
        /* 外楔取哪一侧：法线固定为行进方向 +90°，故 Math 逆时针转角
           （cross>0）时 n1/n2 指向内侧，外楔在 -n1/-n2 一侧；顺时针
           转角时 n1/n2 直接指向外侧。side=±1 统一两种情形。 */
        side = (a->m_dx * b->m_dy - a->m_dy * b->m_dx > 0.0f) ? -1.0f
                                                              : 1.0f;
        if (join == (int)XPainterPenJoinStyle_RoundJoin)
        {
            /* RoundJoin：外切圆弧扇区（6 段近似，对标 Qt 圆角连接）。 */
            PainterStrokePoly piece;
            float base = atan2f(side * a->m_ny, side * a->m_nx);
            float delta = atan2f(side * b->m_ny, side * b->m_nx) - base;
            int s;
            while (delta > 3.14159265358979f) delta -= 6.28318530717959f;
            while (delta < -3.14159265358979f) delta += 6.28318530717959f;
            piece.m_n = 0;
            piece.m_xs[piece.m_n] = vx;
            piece.m_ys[piece.m_n] = vy;
            ++piece.m_n;
            for (s = 0; s <= 6; ++s)
            {
                float ang = base + delta * (float)s / 6.0f;
                piece.m_xs[piece.m_n] = vx + cosf(ang) * hw;
                piece.m_ys[piece.m_n] = vy + sinf(ang) * hw;
                ++piece.m_n;
            }
            ok = painterStrokeEmit(self, &piece, inverse, color);
        }
        else if (join == (int)XPainterPenJoinStyle_MiterJoin &&
                 denom > 1.0e-6f &&
                 sqrtf(2.0f / denom) <= miterLimit)
        {
            /* MiterJoin：延长到两偏移线交点 m = v±(n1+n2)/(1+cosθ)。
               miter 长度/笔宽 = sqrt(2/(1+cosθ))（对标 Qt 以笔宽为
               基准的 miterLimit 口径），超过 XPainter_setMiterLimit
               设置的阈值时回退 Bevel（Qt 默认 2，下限 1）。 */
            PainterStrokePoly piece;
            float mx = vx + side * bdx / denom;
            float my = vy + side * bdy / denom;
            piece.m_n = 4;
            piece.m_xs[0] = vx;      piece.m_ys[0] = vy;
            piece.m_xs[1] = vx + side * a->m_nx;
            piece.m_ys[1] = vy + side * a->m_ny;
            piece.m_xs[2] = mx;      piece.m_ys[2] = my;
            piece.m_xs[3] = vx + side * b->m_nx;
            piece.m_ys[3] = vy + side * b->m_ny;
            ok = painterStrokeEmit(self, &piece, inverse, color);
        }
        else
        {
            /* BevelJoin（默认）：直连两边的外楔三角形（补角）。 */
            PainterStrokePoly piece;
            piece.m_n = 3;
            piece.m_xs[0] = vx;
            piece.m_ys[0] = vy;
            piece.m_xs[1] = vx + side * a->m_nx;
            piece.m_ys[1] = vy + side * a->m_ny;
            piece.m_xs[2] = vx + side * b->m_nx;
            piece.m_ys[2] = vy + side * b->m_ny;
            ok = painterStrokeEmit(self, &piece, inverse, color);
        }
    }
    if (!closed && ok)
    {
        PainterStrokeSeg* first = &segs[0];
        PainterStrokeSeg* last = &segs[segCount - 1];
        /* CapStyle 作用于开放子路径两端（对标 Qt：虚线每节两端也加
           帽，DotLine+RoundCap 即圆点）。 */
        ok = painterStrokeCap(self, first->m_x0, first->m_y0,
                              -first->m_dx, -first->m_dy, hw, cap,
                              inverse, color);
        if (ok)
            ok = painterStrokeCap(self,
                                  last->m_x0 + last->m_dx * last->m_len,
                                  last->m_y0 + last->m_dy * last->m_len,
                                  last->m_dx, last->m_dy, hw, cap,
                                  inverse, color);
    }
    for (i = 0; i < segCount && ok; ++i)
        ok = painterStrokeEmit(self, &polys[i], inverse, color);
    XFree_Hybrid(segs);
    XFree_Hybrid(polys);
    return ok;
}

/**
 * @brief      描边一条轮廓（设备坐标）：有虚线节距时按节距拆分。
 * @details    节距单位为笔宽倍数（对标 Qt qt_scale_dash_pattern：段长
 *             = pattern × pen width），相位沿整条轮廓连续推进并在每个
 *             原始顶点处断开事件点，保证实段内部的拐角仍生成 join；
 *             每个实段作为开放子路径加端帽。虚线在闭合轮廓上按开放
 *             子路径处理（首尾相接处为对接端帽，对标 Qt 虚线闭合路径
 *             在起点断开）。空节距已由 painterDashPattern 回退实线。
 */
static bool painterStrokeContour(XPainter* self, const float* px,
                                 const float* py, int count, bool closed,
                                 float hw, float width, int cap, int join,
                                 float miterLimit,
                                 const float* pat, int patCount,
                                 const XImageTransform* inverse,
                                 uint32_t color)
{
    float* sx;
    float* sy;
    int maxPoints;
    int subCount = 0;
    int segLoop = closed ? count : count - 1;
    int patIdx = 0;
    int i;
    float patPos = 0.0f;
    bool on = true;
    bool ok = true;
    if (!pat)
        return painterStrokeSubPoly(self, px, py, count, closed, hw, cap,
                                    join, miterLimit, inverse, color);
    if (count < 2 || segLoop < 1) return true;
    maxPoints = count * (patCount + 1) + 2;
    sx = (float*)XMalloc_Hybrid((size_t)maxPoints * sizeof(float));
    sy = (float*)XMalloc_Hybrid((size_t)maxPoints * sizeof(float));
    if (!sx || !sy)
    {
        XFree_Hybrid(sx);
        XFree_Hybrid(sy);
        return false;
    }
    for (i = 0; i < segLoop && ok; ++i)
    {
        int j = (i + 1) % count;
        float x0 = px[i], y0 = py[i];
        float dx = px[j] - x0, dy = py[j] - y0;
        float len = sqrtf(dx * dx + dy * dy);
        float consumed = 0.0f;
        if (len < 1.0e-6f) continue;
#define XPAINTER_STROKE_APPEND(cxp, cyp)                                  \
    do                                                                    \
    {                                                                     \
        if (subCount < maxPoints)                                         \
        {                                                                 \
            if (subCount == 0 ||                                          \
                fabsf(sx[subCount - 1] - (cxp)) > 1.0e-6f ||              \
                fabsf(sy[subCount - 1] - (cyp)) > 1.0e-6f)                \
            {                                                             \
                sx[subCount] = (cxp);                                     \
                sy[subCount] = (cyp);                                     \
                ++subCount;                                               \
            }                                                             \
        }                                                                 \
    } while (0)
        if (on) XPAINTER_STROKE_APPEND(x0, y0); /* 段首入列。 */
        while (consumed < len - 1.0e-6f && ok)
        {
            float segFull = pat[patIdx] * width;
            float remain;
            float step;
            if (segFull <= 0.0f) segFull = 1.0f; /* 退化节距保护。 */
            remain = segFull - patPos;
            if (remain <= 1.0e-6f)
            {
                /* 节距段耗尽：实段先补终点，再翻转画/空状态。 */
                if (on) XPAINTER_STROKE_APPEND(x0 + dx * (consumed / len),
                                               y0 + dy * (consumed / len));
                patIdx = (patIdx + 1) % patCount;
                patPos = 0.0f;
                on = !on;
                if (!on && subCount >= 2)
                    ok = painterStrokeSubPoly(self, sx, sy, subCount,
                                              false, hw, cap, join,
                                              miterLimit, inverse, color);
                if (!on) subCount = 0;
                else XPAINTER_STROKE_APPEND(x0 + dx * (consumed / len),
                                            y0 + dy * (consumed / len));
                continue;
            }
            step = remain < (len - consumed) ? remain : (len - consumed);
            consumed += step;
            patPos += step;
            if (patPos >= segFull - 1.0e-6f)
            {
                if (on) XPAINTER_STROKE_APPEND(x0 + dx * (consumed / len),
                                               y0 + dy * (consumed / len));
                patIdx = (patIdx + 1) % patCount;
                patPos = 0.0f;
                on = !on;
                if (!on && subCount >= 2)
                    ok = painterStrokeSubPoly(self, sx, sy, subCount,
                                              false, hw, cap, join,
                                              miterLimit, inverse, color);
                if (!on) subCount = 0;
                else XPAINTER_STROKE_APPEND(x0 + dx * (consumed / len),
                                            y0 + dy * (consumed / len));
            }
            /* 段末自然结束（未撞节距边界）：终点由下一段段首入列或
               循环外的收尾补上。 */
        }
        if (on) XPAINTER_STROKE_APPEND(px[j], py[j]);
#undef XPAINTER_STROKE_APPEND
    }
    if (on && subCount >= 2 && ok)
        ok = painterStrokeSubPoly(self, sx, sy, subCount, false, hw, cap,
                                  join, miterLimit, inverse, color);
    XFree_Hybrid(sx);
    XFree_Hybrid(sy);
    return ok;
}

/**
 * @brief      几何描边入口：设备笔宽 > 1 时接管 strokePath/drawPath
 *             的描边（P1-B3）。
 * @return true=已接管（含 NoPen 无输出）；false=交回旧逐段 drawLine
 *         管线（1px 默认笔、Picture 录制/回放后端、变换不可逆——
 *         保证默认笔逐像素零回归）。
 */
static bool painterPathStrokeWide(XPainter* self,
                                  const PainterPathFillContour* contours,
                                  int contourCount)
{
    XImageTransform transform;
    XImageTransform inverse;
    const float* pat = NULL;
    int patCount = 0;
    int cap = (int)XPainterPenCapStyle_FlatCap;
    int join = (int)XPainterPenJoinStyle_BevelJoin;
    float miterLimit = XPAINTER_STROKE_MITER_LIMIT;
    uint32_t color;
    float* dev = NULL;
    size_t total = 0;
    size_t offset = 0;
    float widthF;
    float hw;
    int width;
    int c;
    int i;
    bool ok = true;
    if (!self || !contours || contourCount <= 0) return false;
    if (self->m_deviceKind != XPainterDevice_Image)
        return false; /* Picture 录制/回放保持旧管线（录制契约）。 */
#if XPAINTER_PENSTYLE_ON
    if (self->m_state.m_penStyle == XPainterPenStyle_NoPen)
        return true; /* NoPen：真无绘制，接管后直接结束。 */
#endif
    if (!painterEffectiveTransform(&self->m_state, &transform))
        return false;
    /* 笔宽随有效变换缩放：与 painterRaster_drawLineDevice 同一口径
       （非 cosmetic 笔宽 × painterPenWidthScale，退化矩阵按 1px）。 */
    width = self->m_state.m_penWidth;
    if (width >= 1)
    {
        float widthScale = painterPenWidthScale(&transform);
        if (widthScale <= 0.0f)
            width = 1;
        else if (widthScale != 1.0f)
        {
            int scaled = painterRound((float)width * widthScale);
            width = scaled >= 1 ? scaled : 1;
        }
    }
    if (width < 1) width = 1;
    if (width <= 1)
        return false; /* 1px 默认笔：交回旧管线，逐像素零回归。 */
    if (!painterMatrixInvert(&transform, &inverse))
        return false; /* 奇异变换无法逆映射描边片，交回旧管线。 */
#if XPAINTER_PENSTYLE_ON
    cap = (int)self->m_state.m_penCap;
    join = (int)self->m_state.m_penJoin;
    miterLimit = self->m_state.m_miterLimit; /* 对标 QPen::miterLimit。 */
    /* 空节距（CustomDashLine 未设置 pattern）在此返回 false → 实线，
       与 drawLine 管线同一判定（对标 Qt 空 pattern = 实线）。 */
    if (!painterDashPattern(self, &pat, &patCount))
    {
        pat = NULL;
        patCount = 0;
    }
#endif
    color = self->m_state.m_penColor; /* 透明度由填充管线统一施加。 */
    widthF = (float)width;
    hw = widthF * 0.5f;
    for (c = 0; c < contourCount; ++c)
        total += (size_t)contours[c].m_count;
    if (total < 2) return true;
    if (total > ((size_t)-1) / (2u * sizeof(float))) return false;
    dev = (float*)XMalloc_Hybrid(total * 2u * sizeof(float));
    if (!dev) return false;
    for (c = 0; c < contourCount && ok; ++c)
    {
        const PainterPathFillContour* contour = &contours[c];
        float* dxs = dev + offset;
        float* dys = dev + offset + total;
        for (i = 0; i < contour->m_count; ++i)
        {
            if (!painterMapPoint(&transform, contour->m_xs[i],
                                 contour->m_ys[i], &dxs[i], &dys[i]))
            {
                ok = false;
                break;
            }
        }
        if (ok)
            ok = painterStrokeContour(self, dxs, dys, contour->m_count,
                                      contour->m_closed, hw, widthF, cap,
                                      join, miterLimit, pat, patCount,
                                      &inverse, color);
        offset += (size_t)contour->m_count;
    }
    XFree_Hybrid(dev);
    return ok;
}

static bool painterPathDraw(XPainter* self, const XPainterPath* path,
                            bool fill, bool stroke, float offsetX,
                            float offsetY)
{
    PainterPathFillContour* contours = NULL;
    int contourCount = 0;
    int contourCapacity = 0;
    int i;
    if (!self) return false;
    if (!path || path->m_elementCount == 0) return true;
    if (self->m_deviceKind == XPainterDevice_None) return false;
#if XPLATFORMINTEGRATION_ON && XGPU_ON
#if XPAINTER_CLIP_ON
    /* GPU 会话 + 精确路径裁剪：AA 覆盖图现在由
       painterFillContoursAntialiased 把路径掩码**烘进覆盖率**后经
       drawAlphaBitmap 直绘（M4a 2026-11-22）——该通道能表达单矩形
       scissor + 掩码，路径填充不再需要整段软件重放。
       残留不可表达形态只有「多矩形区域 + 路径裁剪」（scissor 表达不了
       区域并集，掩码也不含区域信息）⇒ 仍走软件局部提交兜底。
       2026-11-23 实锅：本早期门控未随 M4a 收口，clip-path-aa 场景在
       VK 下整块路径填充被导向软件批画布后丢失（VK 像素对照 2037px）。 */
    if (self->m_gpuActive && painterClipPathActive(self))
    {
        bool regionExpressible = true;
#if XPAINTER_CLIP_REGION_ON
        regionExpressible = self->m_state.m_clipRegion.count <= 1;
#endif
        if (!regionExpressible)
        {
            PainterGpuPathArgs args;
            args.m_path = path;
            args.m_fill = fill;
            args.m_stroke = stroke;
            if (xpainter_prof_requested())
                ++g_xpainterProf.m_bdPath;
            return painterGpuSubmitSoftwareCommand(self,
                                                   painterGpuPathCommand,
                                                   &args);
        }
    }
#endif /* XPAINTER_CLIP_ON */
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
    if (!painterPathBuildContours(path, offsetX, offsetY, &contours,
                                  &contourCount, &contourCapacity))
        return false;
    /* 对标 QPainter::drawPath/fillPath：填充规则取 path.fillRule()
       （QPainterPath 默认 OddEvenFill），Winding 走非零环绕计数管线。 */
    if (fill && contourCount > 0 &&
        !painterFillPathContours(self, contours, contourCount,
                                 XPainterPath_fillRule(path)))
        goto fail;
    if (stroke)
    {
        /* 几何描边器（P1-B3）：设备笔宽 > 1 时按笔宽把路径向两侧偏移
           成描边多边形进填充管线——JoinStyle（Bevel 补角/Miter 斜接/
           Round 圆弧）与 CapStyle（Flat/Square/Round）生效，且自动
           获得 AA/透明度/合成/裁剪/GPU 局部提交；返回 false（1px
           默认笔、Picture 录制/回放、奇异变换）时走下方逐段 drawLine
           旧管线，保证默认笔逐像素零回归。 */
        if (painterPathStrokeWide(self, contours, contourCount))
        {
            painterPathFillContoursFree(&contours, &contourCount,
                                        &contourCapacity);
            return true;
        }
        for (i = 0; i < contourCount; ++i)
            if (!painterDrawPolyLineFloat(self, contours[i].m_xs,
                                          contours[i].m_ys,
                                          contours[i].m_count,
                                          contours[i].m_closed))
                goto fail;
    }
    painterPathFillContoursFree(&contours, &contourCount, &contourCapacity);
    return true;
fail:
    painterPathFillContoursFree(&contours, &contourCount, &contourCapacity);
    return false;
}

/**
 * @brief      路径绘制统一入口：先做参数/设备校验，再优先派发高层回调。
 * @param self 绘制器指针。
 * @param path 路径对象。
 * @param op 高层回调使用的命令枚举。
 * @param fill 是否填充内部。
 * @param stroke 是否描边轮廓。
 * @return 绘制成功返回 true。
 */
static bool painterPathDrawDispatch(XPainter* self, const XPainterPath* path,
                                    XPainterPathOp op, bool fill, bool stroke)
{
    if (!self) return false;
    if (!path || path->m_elementCount == 0) return true;
    if (self->m_deviceKind == XPainterDevice_None) return false;
    if (self->m_drawPath)
        return self->m_drawPath(self, op, path);
    return painterPathDraw(self, path, fill, stroke, 0.0f, 0.0f);
}

bool XPainter_drawPath(XPainter* self, const XPainterPath* path)
{
    return painterPathDrawDispatch(self, path, XPainterPathOp_Draw, true, true);
}

bool XPainter_fillPath(XPainter* self, const XPainterPath* path)
{
    return painterPathDrawDispatch(self, path, XPainterPathOp_Fill, true, false);
}

bool XPainter_strokePath(XPainter* self, const XPainterPath* path)
{
    return painterPathDrawDispatch(self, path, XPainterPathOp_Stroke, false, true);
}
#endif /* XPAINTER_PATH_ON */



bool XPainter_save(XPainter* self)
{
    if (!self || self->m_deviceKind == XPainterDevice_None || !self->m_save)
        return false;
    return self->m_save(self);
}

bool XPainter_restore(XPainter* self)
{
    if (!self || self->m_deviceKind == XPainterDevice_None || !self->m_restore)
        return false;
    return self->m_restore(self);
}

void XPainter_setPen(XPainter* self, uint32_t color)
{
    if (self && self->m_deviceKind != XPainterDevice_None)
    {
        self->m_state.m_penColor = color;
#if XPAINTER_PENSTYLE_ON
        /* QPainter::setPen(const QColor&) constructs a fresh QPen with
           SolidLine, width 1, SquareCap and BevelJoin defaults. */
        self->m_state.m_penStyle = XPainterPenStyle_SolidLine;
        self->m_state.m_penWidth = 1;
        self->m_state.m_penCap = XPainterPenCapStyle_SquareCap;
        self->m_state.m_penJoin = XPainterPenJoinStyle_BevelJoin;
        self->m_state.m_miterLimit = 2.0f; /* 全新 QPen 复位默认 miterLimit。 */
#endif /* XPAINTER_PENSTYLE_ON */
        painterRecord_penState(self);
    }
}

#if XPAINTER_PENSTYLE_ON
void XPainter_setPen_2(XPainter* self, XPainterPenStyle style)
{
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    /* QPen(Qt::PenStyle) 直接保存传入枚举，不对超出公开范围的数值做
       额外钳位；未知样式绘制时由后端按普通实线退化。 */
    self->m_state.m_penColor = 0xff000000u;
    self->m_state.m_penWidth = 1;
    self->m_state.m_penStyle = style;
    self->m_state.m_penCap = XPainterPenCapStyle_SquareCap;
    self->m_state.m_penJoin = XPainterPenJoinStyle_BevelJoin;
    self->m_state.m_miterLimit = 2.0f; /* 全新 QPen 复位默认 miterLimit。 */
    painterRecord_penState(self);
}
#endif /* XPAINTER_PENSTYLE_ON */

uint32_t XPainter_penColor(const XPainter* self)
{
    return self ? self->m_state.m_penColor : 0u;
}

void XPainter_setPenWidth(XPainter* self, int width)
{
    if (!self || self->m_deviceKind == XPainterDevice_None)
        return;
    /* 对齐 QPen::setWidth（Qt 6.8 qpen.cpp:588-598）：0 表示 cosmetic
       pen，负值和 15 位以上宽度超出 Qt 允许范围时保持旧值不变；软件
       光栅绘制时再将 0 解释为一像素宽，保证状态值与实际显示宽度分别
       符合 Qt 语义。越界时 Qt 走 qWarning 后 return，本实现此前静默
       忽略（调用方无从区分「被拒」与「已生效」），现按 Qt 口径告警。 */
    if (width < 0 || width >= (1 << 15))
    {
        XPrintf("[XPainter] QPen::setWidth: Setting a pen width that is "
                "out of range\n");
        return;
    }
    self->m_state.m_penWidth = width;
    painterRecord_penState(self);
}

int XPainter_penWidth(const XPainter* self)
{
    return self ? self->m_state.m_penWidth : 0;
}

void XPainter_setBrush(XPainter* self, uint32_t color)
{
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    self->m_state.m_brushColor = color;
#if XPAINTER_BRUSH_ON
    self->m_state.m_brush.m_color = color;
    self->m_state.m_brush.m_style = XPainterBrushStyle_SolidPattern;
    /* QPainter::setBrush(const QColor&) replaces the brush object.  Do not
       leave an old gradient payload observable through XPainter_brush(). */
    XMemset(&self->m_state.m_brush.m_gradient, 0,
           sizeof(self->m_state.m_brush.m_gradient));
#endif /* XPAINTER_BRUSH_ON */
    painterRecord_brush(self);
}

#if XPAINTER_BRUSH_ON
void XPainter_setBrush_2(XPainter* self, XPainterBrushStyle style)
{
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    /* QBrush(Qt::BrushStyle) 通过 qbrush_check_type 拒绝渐变和纹理
       类型；其他位值由 Qt 原样放入 brush style。 */
    if (style == XPainterBrushStyle_LinearGradientPattern ||
        style == XPainterBrushStyle_RadialGradientPattern ||
        style == XPainterBrushStyle_ConicalGradientPattern ||
        style == XPainterBrushStyle_TexturePattern)
        style = XPainterBrushStyle_NoBrush;
    self->m_state.m_brushColor = 0xff000000u;
    self->m_state.m_brush.m_color = 0xff000000u;
    self->m_state.m_brush.m_style = style;
    XMemset(&self->m_state.m_brush.m_gradient, 0,
           sizeof(self->m_state.m_brush.m_gradient));
    painterRecord_brush(self);
}
#endif /* XPAINTER_BRUSH_ON */

uint32_t XPainter_brushColor(const XPainter* self)
{
    return self ? self->m_state.m_brushColor : 0u;
}
#if XPAINTER_PENSTYLE_ON
void XPainter_setPenStyle(XPainter* self, XPainterPenStyle style)
{
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    /* 对标 QPen::setStyle：Qt 不会替调用者校验枚举范围。 */
    self->m_state.m_penStyle = style;
    painterRecord_penState(self);
}

XPainterPenStyle XPainter_penStyle(const XPainter* self)
{
    return self ? self->m_state.m_penStyle : XPainterPenStyle_SolidLine;
}

void XPainter_setPenCapStyle(XPainter* self, XPainterPenCapStyle cap)
{
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    /* 对标 QPen::setCapStyle：未知位值原样保留。 */
    self->m_state.m_penCap = cap;
    painterRecord_penState(self);
}

XPainterPenCapStyle XPainter_penCapStyle(const XPainter* self)
{
    return self ? self->m_state.m_penCap : XPainterPenCapStyle_SquareCap;
}

void XPainter_setPenJoinStyle(XPainter* self, XPainterPenJoinStyle join)
{
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    /* 对标 QPen::setJoinStyle：未知位值原样保留。 */
    self->m_state.m_penJoin = join;
    painterRecord_penState(self);
}

XPainterPenJoinStyle XPainter_penJoinStyle(const XPainter* self)
{
    return self ? self->m_state.m_penJoin : XPainterPenJoinStyle_BevelJoin;
}

void XPainter_setMiterLimit(XPainter* self, float limit)
{
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    /* 对标 QPen::setMiterLimit（Qt 6.8 qpen.cpp:540-544）：Qt 只做
       detach() 后原样存储 d->miterLimit，既不钳位也不告警；本实现
       此前钳位到 ≥1.0f，令状态观测值与 Qt 不一致（miterLimit() 回读
       偏大）。现按 Qt 语义原样存储：阈值 ≤1（含 NaN）时后续转角
       比较恒为「超限」，回退 Bevel——可见绘制结果不变，仅状态口径
       与 Qt 对齐。 */
    self->m_state.m_miterLimit = limit;
    painterRecord_penState(self);
}

float XPainter_miterLimit(const XPainter* self)
{
    return self ? self->m_state.m_miterLimit : 2.0f;
}
#endif /* XPAINTER_PENSTYLE_ON */

#if XPAINTER_PENSTYLE_ON
void XPainter_setDashPattern(XPainter* self, const float* pattern,
                             int count)
{
    int i;
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    if (!pattern || count <= 0) {
        self->m_state.m_dashCount = 0;
        return;
    }
    if (count > 16) count = 16;
    for (i = 0; i < count; ++i)
        self->m_state.m_dashPattern[i] = pattern[i];
    self->m_state.m_dashCount = count;
    painterRecord_penState(self);
}

int XPainter_dashPattern(const XPainter* self, float* out, int capacity)
{
    int i;
    if (!self) return 0;
    if (out && capacity > 0) {
        for (i = 0; i < self->m_state.m_dashCount && i < capacity; ++i)
            out[i] = self->m_state.m_dashPattern[i];
    }
    return self->m_state.m_dashCount;
}
#endif /* XPAINTER_PENSTYLE_ON */

#if XPAINTER_BRUSH_ON
void XPainterGradient_initLinear(XPainterGradient* g, float x1, float y1,
                                 float x2, float y2)
{
    if (!g) return;
    XMemset(g, 0, sizeof(*g));
    g->m_type = XPainterGradientType_Linear;
    g->m_startX = x1; g->m_startY = y1;
    g->m_endX = x2;   g->m_endY = y2;
}

void XPainterGradient_initRadial(XPainterGradient* g, float cx, float cy,
                                 float radius, float focalX, float focalY)
{
    if (!g) return;
    XMemset(g, 0, sizeof(*g));
    g->m_type = XPainterGradientType_Radial;
    g->m_centerX = cx; g->m_centerY = cy;
    g->m_focalX = focalX; g->m_focalY = focalY;
    g->m_radius = radius;
}

void XPainterGradient_initConical(XPainterGradient* g, float cx, float cy,
                                  float angleDeg)
{
    if (!g) return;
    XMemset(g, 0, sizeof(*g));
    g->m_type = XPainterGradientType_Conical;
    g->m_centerX = cx; g->m_centerY = cy;
    g->m_angleDeg = angleDeg;
}

void XPainterGradient_addStop(XPainterGradient* g, float position, uint32_t color)
{
    int index;
    if (!g || !isfinite(position) || position < 0.0f || position > 1.0f)
        return;
    index = 0;
    while (index < g->m_stopCount &&
           g->m_stops[index].m_position < position)
        ++index;
    if (index < g->m_stopCount &&
        g->m_stops[index].m_position == position)
    {
        /* QGradient::setColorAt() replaces an existing stop at the same
           position instead of appending a duplicate. */
        g->m_stops[index].m_color = color;
        return;
    }
    if (g->m_stopCount >= XPAINTER_GRADIENT_MAX_STOPS)
        return;
    XMemmove(&g->m_stops[index + 1], &g->m_stops[index],
            (size_t)(g->m_stopCount - index) * sizeof(g->m_stops[0]));
    g->m_stops[index].m_position = position;
    g->m_stops[index].m_color = color;
    ++g->m_stopCount;
}

void XPainter_setBrushStyle(XPainter* self, XPainterBrushStyle style)
{
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    /* QBrush::setStyle 使用同一个类型检查，渐变/纹理调用会被忽略；
       其余枚举值（包括未知值）原样保存。 */
    if (style == XPainterBrushStyle_LinearGradientPattern ||
        style == XPainterBrushStyle_RadialGradientPattern ||
        style == XPainterBrushStyle_ConicalGradientPattern ||
        style == XPainterBrushStyle_TexturePattern)
        return;
    /* QBrush::setStyle() 从渐变样式切换到普通样式时会分离为新的普通
       画刷数据。新数据不再包含渐变载荷，因此 XPainter_brush() 不能继续
       暴露旧的停止点和几何参数。 */
    if (self->m_state.m_brush.m_style == XPainterBrushStyle_LinearGradientPattern ||
        self->m_state.m_brush.m_style == XPainterBrushStyle_RadialGradientPattern ||
        self->m_state.m_brush.m_style == XPainterBrushStyle_ConicalGradientPattern)
    {
        XMemset(&self->m_state.m_brush.m_gradient, 0,
               sizeof(self->m_state.m_brush.m_gradient));
    }
    self->m_state.m_brush.m_style = style;
    painterRecord_brush(self);
}

XPainterBrushStyle XPainter_brushStyle(const XPainter* self)
{
    return self ? self->m_state.m_brush.m_style : XPainterBrushStyle_NoBrush;
}

void XPainter_setBrushGradient(XPainter* self, const XPainterGradient* gradient)
{
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    if (!gradient)
    {
        self->m_state.m_brush.m_style = XPainterBrushStyle_SolidPattern;
        /* 无渐变时保持现有 QBrush 颜色；仅清空渐变载荷。 */
        XMemset(&self->m_state.m_brush.m_gradient, 0,
               sizeof(self->m_state.m_brush.m_gradient));
        /* Qt QPainter::setBrush() 会标记 DirtyBrush。渐变载荷不能由
           当前固定长度 Picture opcode 表达，但切回纯色样式可以安全
           记录；否则回放到已有渐变状态时会错误保留旧渐变。 */
        painterRecord_brush(self);
        return;
    }
    /* QBrush(const QGradient&) 以 QColor() 构造画刷，color().rgb() 按
       Qt 6.8 返回 opaque black (0xff000000)，而不是沿用旧画刷颜色。 */
    self->m_state.m_brushColor = 0xff000000u;
    self->m_state.m_brush.m_color = 0xff000000u;
    self->m_state.m_brush.m_gradient = *gradient;
    switch (gradient->m_type)
    {
        case XPainterGradientType_Radial:
            self->m_state.m_brush.m_style =
                XPainterBrushStyle_RadialGradientPattern;
            break;
        case XPainterGradientType_Conical:
            self->m_state.m_brush.m_style =
                XPainterBrushStyle_ConicalGradientPattern;
            break;
        case XPainterGradientType_Linear:
        default:
            self->m_state.m_brush.m_style =
                XPainterBrushStyle_LinearGradientPattern;
            break;
    }
    painterRecord_brushGradient(self);
}

void XPainter_brush(const XPainter* self, XPainterBrush* out)
{
    if (!out) return;
    if (!self)
    {
        XMemset(out, 0, sizeof(*out));
        return;
    }
    *out = self->m_state.m_brush;
}
#endif /* XPAINTER_BRUSH_ON */

#if XPAINTER_BRUSH_ORIGIN_ON
void XPainter_setBrushOrigin(XPainter* self, float x, float y)
{
    if (!self || self->m_deviceKind == XPainterDevice_None)
        return;
    self->m_state.m_brushOriginX = x;
    self->m_state.m_brushOriginY = y;
    /* Qt QPainter::setBrushOrigin() 每次调用都会标记 DirtyBrushOrigin；
       Picture 后端因此也要保留重复设置，不能按值去重。 */
    painterRecord_brushOrigin(self);
}

XPoint XPainter_brushOrigin(const XPainter* self)
{
    XPointF origin;
    XPoint out;
    /* [按值返回 2026-11-25] 原 void(self, XPoint* out)：未激活/为空 ⇒ (0,0)。 */
    out.x = 0;
    out.y = 0;
    if (!self || self->m_deviceKind == XPainterDevice_None)
        return out;
    origin.x = self->m_state.m_brushOriginX;
    origin.y = self->m_state.m_brushOriginY;
    /* XPointF_toPoint 与 Qt QPointF::toPoint 一样，对负数也采用对称
       四舍五入；painterRound() 的正数优化不适用于这里。 */
    return XPointF_toPoint(&origin);
}
#endif /* XPAINTER_BRUSH_ORIGIN_ON */



#if XPAINTER_CLIP_ON
/** @brief 把逻辑矩形按当前组合变换映射为设备坐标包围矩形。 */
static bool painterMapClipRect(const XPainterState* state, const XRect* rect,
                               XRect* out)
{
    XImageTransform transform;
    float minX;
    float minY;
    float maxX;
    float maxY;
    int left;
    int top;
    int right;
    int bottom;
    int64_t width;
    int64_t height;
    if (!state || !rect || !out) return false;
    XMemset(out, 0, sizeof(*out));
    /* 即使裁剪区域为空，Qt 仍保留其逻辑原点；继续映射退化矩形，
       让 clipBoundingRect() 能返回该原点和零宽高。 */
    if (!painterEffectiveTransform(state, &transform) ||
        !painterMapRectCorners(&transform, rect, &minX, &minY, &maxX, &maxY))
        return false;
    left = painterFloorInt(minX);
    top = painterFloorInt(minY);
    right = painterCeilInt(maxX);
    bottom = painterCeilInt(maxY);
    width = (int64_t)right - (int64_t)left;
    height = (int64_t)bottom - (int64_t)top;
    out->x = left;
    out->y = top;
    out->width = width > INT_MAX ? INT_MAX : (width > 0 ? (int)width : 0);
    out->height = height > INT_MAX ? INT_MAX : (height > 0 ? (int)height : 0);
    return true;
}

void XPainter_setClipRect(XPainter* self, const XRect* rect,
                          XPainterClipOperation operation)
{
    XRect mapped;
    if (!self || self->m_deviceKind == XPainterDevice_None || !rect) return;
    if (operation != XPainterClipOperation_NoClip &&
        operation != XPainterClipOperation_ReplaceClip &&
        operation != XPainterClipOperation_IntersectClip)
        operation = XPainterClipOperation_ReplaceClip;
    if (operation == XPainterClipOperation_NoClip)
    {
        /* Qt replaces the clip history with this NoClip record.  The
           record remains visible to clipBoundingRect()/clipRegion(), while
           the operation marker prevents setClipping(true) from re-enabling
           it. */
        if (!painterMapClipRect(&self->m_state, rect, &mapped)) return;
        self->m_state.m_clipRect = mapped;
#if XPAINTER_CLIP_REGION_ON
        XRegion_clear(&self->m_state.m_clipRegion);
        XRegion_addRect(&self->m_state.m_clipRegion, &mapped);
#endif /* XPAINTER_CLIP_REGION_ON */
        self->m_state.m_hasClipRect = true;
        self->m_state.m_clipOperation = XPainterClipOperation_NoClip;
        self->m_state.m_hasClip = false;
        painterRecord_clipRect(self, rect, operation);
        return;
    }
    if (!painterMapClipRect(&self->m_state, rect, &mapped)) return;

    /* Qt 的非 Picture 引擎在裁剪未启用时把 IntersectClip 简化为 ReplaceClip。 */
    if (!self->m_state.m_hasClip &&
        operation == XPainterClipOperation_IntersectClip)
        operation = XPainterClipOperation_ReplaceClip;

    if (operation == XPainterClipOperation_IntersectClip)
        self->m_state.m_clipRect =
            XRect_intersected(&self->m_state.m_clipRect, &mapped);
    else
        self->m_state.m_clipRect = mapped;

#if XPAINTER_CLIP_REGION_ON
    if (operation == XPainterClipOperation_IntersectClip)
    {
        XRegion mappedRegion;
        XRegion_init(&mappedRegion);
        XRegion_addRect(&mappedRegion, &mapped);
        XRegion_intersected(&self->m_state.m_clipRegion, &mappedRegion,
                           &self->m_state.m_clipRegion);
        XRegion_deinit(&mappedRegion);
    }
    else
    {
        XRegion_clear(&self->m_state.m_clipRegion);
        if (operation != XPainterClipOperation_NoClip)
            XRegion_addRect(&self->m_state.m_clipRegion, &mapped);
    }
#endif /* XPAINTER_CLIP_REGION_ON */

    self->m_state.m_hasClipRect = true;
    self->m_state.m_clipOperation = operation;
    self->m_state.m_hasClip = operation != XPainterClipOperation_NoClip;
    painterRecord_clipRect(self, rect, operation);
}

bool XPainter_hasClipping(const XPainter* self)
{
    return self && self->m_deviceKind != XPainterDevice_None &&
           self->m_state.m_hasClip &&
           self->m_state.m_clipOperation != XPainterClipOperation_NoClip;
}

void XPainter_setClipping(XPainter* self, bool enable)
{
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    if (XPainter_hasClipping(self) == enable) return;
    if (enable && (!self->m_state.m_hasClipRect ||
                   self->m_state.m_clipOperation ==
                       XPainterClipOperation_NoClip))
        return;
    self->m_state.m_hasClip = enable;
    painterRecord_clipEnabled(self);
}

XRect XPainter_clipBoundingRect(const XPainter* self)
{
    XImageTransform transform;
    XImageTransform inverse;
    float minX;
    float minY;
    float maxX;
    float maxY;
    int left;
    int top;
    int right;
    int bottom;
    int64_t width;
    int64_t height;
    XRect out;
    /* [按值返回 2026-11-25] 原 void(self, XRect* out)：先清零，未设置裁剪或
     * 变换不可逆 ⇒ 保持零矩形，逐值不变。 */
    XRect_init(&out, 0, 0, 0, 0);
    if (!self || self->m_deviceKind == XPainterDevice_None ||
        !self->m_state.m_hasClipRect)
        return out;
    if (!painterEffectiveTransform(&self->m_state, &transform) ||
        !painterMatrixInvert(&transform, &inverse) ||
        !painterMapRectCorners(&inverse, &self->m_state.m_clipRect,
                               &minX, &minY, &maxX, &maxY))
        return out;
    left = painterFloorInt(minX);
    top = painterFloorInt(minY);
    right = painterCeilInt(maxX);
    bottom = painterCeilInt(maxY);
    width = (int64_t)right - (int64_t)left;
    height = (int64_t)bottom - (int64_t)top;
    out.x = left;
    out.y = top;
    out.width = width > INT_MAX ? INT_MAX : (width > 0 ? (int)width : 0);
    out.height = height > INT_MAX ? INT_MAX : (height > 0 ? (int)height : 0);
    return out;
}

#if XPAINTER_CLIP_REGION_ON
void XPainter_setClipRegion(XPainter* self, const XRegion* region,
                            XPainterClipOperation operation)
{
    XRegion mapped;
    XRect mappedBounds;
    XImageTransform transform;
    if (!self || self->m_deviceKind == XPainterDevice_None || !region)
        return;
    if (operation != XPainterClipOperation_NoClip &&
        operation != XPainterClipOperation_ReplaceClip &&
        operation != XPainterClipOperation_IntersectClip)
        operation = XPainterClipOperation_ReplaceClip;
    if (!painterEffectiveTransform(&self->m_state, &transform))
        return;

    XRegion_init(&mapped);
    for (int i = 0; i < region->count; ++i)
    {
        XRect mappedRect;
        if (painterMapClipRect(&self->m_state, &region->rects[i],
                               &mappedRect))
            XRegion_addRect(&mapped, &mappedRect);
    }
    XRegion_boundingRect(&mapped, &mappedBounds);

    if (operation == XPainterClipOperation_NoClip)
    {
        /* Preserve the NoClip record for Qt-compatible clip queries while
           marking the operation as disabled for hasClipping(). */
        XRegion_copy(&mapped, &self->m_state.m_clipRegion);
        self->m_state.m_clipRect = mappedBounds;
        self->m_state.m_hasClipRect = true;
        self->m_state.m_clipOperation = XPainterClipOperation_NoClip;
        self->m_state.m_hasClip = false;
        painterRecord_clipRegion(self, region, operation);
        XRegion_deinit(&mapped);
        return;
    }

    /* 与 Qt 非 Picture 引擎一致：未启用旧裁剪时，相交操作从替换开始。 */
    if (!self->m_state.m_hasClip &&
        operation == XPainterClipOperation_IntersectClip)
        operation = XPainterClipOperation_ReplaceClip;
    if (operation == XPainterClipOperation_IntersectClip)
        XRegion_intersected(&self->m_state.m_clipRegion, &mapped,
                            &self->m_state.m_clipRegion);
    else
    {
        if (operation != XPainterClipOperation_NoClip)
            XRegion_copy(&mapped, &self->m_state.m_clipRegion);
    }
    if (operation == XPainterClipOperation_IntersectClip)
        XRegion_boundingRect(&self->m_state.m_clipRegion, &mappedBounds);
    self->m_state.m_clipRect = mappedBounds;
    self->m_state.m_hasClipRect = true;
    self->m_state.m_clipOperation = operation;
    self->m_state.m_hasClip = operation != XPainterClipOperation_NoClip;
    painterRecord_clipRegion(self, region, operation);
    XRegion_deinit(&mapped);
}

void XPainter_clipRegion(const XPainter* self, XRegion* out)
{
    XImageTransform transform;
    XImageTransform inverse;
    if (!out) return;
    XRegion_clear(out);
    if (!self || self->m_deviceKind == XPainterDevice_None ||
        !self->m_state.m_hasClipRect ||
        !painterEffectiveTransform(&self->m_state, &transform) ||
        !painterMatrixInvert(&transform, &inverse))
        return;
    for (int i = 0; i < self->m_state.m_clipRegion.count; ++i)
    {
        float minX;
        float minY;
        float maxX;
        float maxY;
        XRect logical;
        if (!painterMapRectCorners(&inverse,
                                   &self->m_state.m_clipRegion.rects[i],
                                   &minX, &minY, &maxX, &maxY))
            continue;
        logical.x = painterFloorInt(minX);
        logical.y = painterFloorInt(minY);
        {
            int right = painterCeilInt(maxX);
            int bottom = painterCeilInt(maxY);
            int64_t width = (int64_t)right - logical.x;
            int64_t height = (int64_t)bottom - logical.y;
            logical.width = width > INT_MAX ? INT_MAX : (width > 0 ? (int)width : 0);
            logical.height = height > INT_MAX ? INT_MAX : (height > 0 ? (int)height : 0);
        }
        XRegion_addRect(out, &logical);
    }
}
#endif /* XPAINTER_CLIP_REGION_ON */
#endif /* XPAINTER_CLIP_ON */
void XPainter_setTransform(XPainter* self, const XImageTransform* matrix,
                           bool combine)
{
    if (!self || self->m_deviceKind == XPainterDevice_None || !matrix)
        return;
    if (combine)
        /* QPainter::setWorldTransform(matrix, true) 使用 matrix * current；
           translate/scale 等便捷操作同样将新变换左乘到当前矩阵。 */
        self->m_state.m_transform =
            painterMatrixMultiply(matrix, &self->m_state.m_transform);
    else
        self->m_state.m_transform = *matrix;
#if XPAINTER_WORLD_MATRIX_ON
    self->m_state.m_worldMatrixEnabled = true;
#endif /* XPAINTER_WORLD_MATRIX_ON */
    painterRecord_transform(self);
}

void XPainter_transform(const XPainter* self, XImageTransform* out)
{
    if (!out) return;
    if (!self)
    {
        XMemset(out, 0, sizeof(*out));
        return;
    }
    *out = self->m_state.m_transform;
}

void XPainter_resetTransform(XPainter* self)
{
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    XMemset(&self->m_state.m_transform, 0, sizeof(XImageTransform));
    self->m_state.m_transform.m11 = 1.0f;
    self->m_state.m_transform.m22 = 1.0f;
    self->m_state.m_transform.m33 = 1.0f;
#if XPAINTER_WORLD_MATRIX_ON
    self->m_state.m_worldMatrixEnabled = false;
#endif /* XPAINTER_WORLD_MATRIX_ON */
#if XPAINTER_VIEW_TRANSFORM_ON
    painterResetViewTransform(self);
#endif /* XPAINTER_VIEW_TRANSFORM_ON */
    painterRecord_transform(self);
#if XPAINTER_VIEW_TRANSFORM_ON
    /* resetTransform() also resets the embedded window/viewport contract;
       emit those fixed records after the matrix record so Picture replay
       reaches the same final state. */
    painterRecord_window(self);
    painterRecord_viewport(self);
    painterRecord_viewTransformEnabled(self);
#endif /* XPAINTER_VIEW_TRANSFORM_ON */
}

void XPainter_translate(XPainter* self, float dx, float dy)
{
    XImageTransform t;
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    t = painterTranslation(dx, dy);
    self->m_state.m_transform =
        painterMatrixMultiply(&t, &self->m_state.m_transform);
#if XPAINTER_WORLD_MATRIX_ON
    self->m_state.m_worldMatrixEnabled = true;
#endif /* XPAINTER_WORLD_MATRIX_ON */
    painterRecord_transform(self);
}

void XPainter_scale(XPainter* self, float sx, float sy)
{
    XImageTransform t;
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    t = painterScale(sx, sy);
    self->m_state.m_transform =
        painterMatrixMultiply(&t, &self->m_state.m_transform);
#if XPAINTER_WORLD_MATRIX_ON
    self->m_state.m_worldMatrixEnabled = true;
#endif /* XPAINTER_WORLD_MATRIX_ON */
    painterRecord_transform(self);
}

void XPainter_rotate(XPainter* self, float degrees)
{
    XImageTransform t;
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    t = painterRotation(degrees);
    self->m_state.m_transform =
        painterMatrixMultiply(&t, &self->m_state.m_transform);
#if XPAINTER_WORLD_MATRIX_ON
    self->m_state.m_worldMatrixEnabled = true;
#endif /* XPAINTER_WORLD_MATRIX_ON */
    painterRecord_transform(self);
}

void XPainter_shear(XPainter* self, float sh, float sv)
{
    XImageTransform t;
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    t = painterShear(sh, sv);
    self->m_state.m_transform =
        painterMatrixMultiply(&t, &self->m_state.m_transform);
#if XPAINTER_WORLD_MATRIX_ON
    self->m_state.m_worldMatrixEnabled = true;
#endif /* XPAINTER_WORLD_MATRIX_ON */
    painterRecord_transform(self);
}

void XPainter_setWorldTransform(XPainter* self, const XImageTransform* matrix,
                                bool combine)
{
    XPainter_setTransform(self, matrix, combine);
}

void XPainter_worldTransform(const XPainter* self, XImageTransform* out)
{
    XPainter_transform(self, out);
}

#if XPAINTER_WORLD_MATRIX_ON
void XPainter_setWorldMatrixEnabled(XPainter* self, bool enabled)
{
    if (!self || self->m_deviceKind == XPainterDevice_None)
        return;
    if (self->m_state.m_worldMatrixEnabled == enabled)
        return;
    self->m_state.m_worldMatrixEnabled = enabled;
    painterRecord_transform(self);
}

bool XPainter_worldMatrixEnabled(const XPainter* self)
{
    return self && self->m_deviceKind != XPainterDevice_None &&
           self->m_state.m_worldMatrixEnabled;
}
#endif /* XPAINTER_WORLD_MATRIX_ON */

void XPainter_combinedTransform(const XPainter* self, XImageTransform* out)
{
    if (!out)
        return;
    if (!self || self->m_deviceKind == XPainterDevice_None ||
        !painterCombinedTransform(&self->m_state, out))
        *out = g_painterIdentityTransform;
}

void XPainter_deviceTransform(const XPainter* self, XImageTransform* out)
{
    /* 内置设备均以 (0,0) 为原点，没有平台窗口附加偏移。 */
    XPainter_combinedTransform(self, out);
}

#if XPAINTER_VIEW_TRANSFORM_ON
void XPainter_setWindow(XPainter* self, const XRect* window)
{
    if (!self || self->m_deviceKind == XPainterDevice_None || !window)
        return;
    self->m_state.m_window = *window;
    self->m_state.m_viewTransformEnabled = true;
    painterRecord_window(self);
    /* Picture 录制器的默认 viewport 可能是零矩形，而回放到 XImage
       时目标设备会有自己的默认 viewport；同步另一侧状态，避免单独
       setWindow() 时错误继承回放目标的默认值。 */
    painterRecord_viewport(self);
}

XRect XPainter_window(const XPainter* self)
{
    /* [按值返回 2026-11-25] 原 void(self, XRect* out)：未激活 ⇒ 零矩形。 */
    if (!self || self->m_deviceKind == XPainterDevice_None)
    {
        XRect zero;
        XRect_init(&zero, 0, 0, 0, 0);
        return zero;
    }
    return self->m_state.m_window;
}

void XPainter_setViewport(XPainter* self, const XRect* viewport)
{
    if (!self || self->m_deviceKind == XPainterDevice_None || !viewport)
        return;
    self->m_state.m_viewport = *viewport;
    self->m_state.m_viewTransformEnabled = true;
    painterRecord_viewport(self);
    /* 同理，保留录制时的逻辑 window，确保单独 setViewport() 的 Picture
       在不同设备尺寸上仍得到同一组合变换。 */
    painterRecord_window(self);
}

XRect XPainter_viewport(const XPainter* self)
{
    /* [按值返回 2026-11-25] 原 void(self, XRect* out)：未激活 ⇒ 零矩形。 */
    if (!self || self->m_deviceKind == XPainterDevice_None)
    {
        XRect zero;
        XRect_init(&zero, 0, 0, 0, 0);
        return zero;
    }
    return self->m_state.m_viewport;
}

void XPainter_setViewTransformEnabled(XPainter* self, bool enabled)
{
    if (!self || self->m_deviceKind == XPainterDevice_None)
        return;
    if (self->m_state.m_viewTransformEnabled == enabled)
        return;
    self->m_state.m_viewTransformEnabled = enabled;
    painterRecord_viewTransformEnabled(self);
}

bool XPainter_viewTransformEnabled(const XPainter* self)
{
    return self && self->m_deviceKind != XPainterDevice_None &&
           self->m_state.m_viewTransformEnabled;
}

XPoint XPainter_mapWindowToViewport(XPainter* self, const XPoint* pos)
{
    /* [按值返回 2026-11-25] 原 bool(self, pos, XPoint* out)：输出在任何失败
     * 路径都恒等于输入（恒等契约），故直接返回该点；原 bool「是否真的应用
     * 了变换」不再暴露。 */
    XPoint out;
    if (pos)
        out = *pos;
    else
    {
        out.x = 0;
        out.y = 0;
    }
    if (!self || self->m_deviceKind == XPainterDevice_None || !pos)
        return out;
    /* 视图变换停用时的恒等语义与 painterViewTransform 同口径：
     * 输出等于输入（未应用缩放是正确结果，非失败）。 */
    if (!self->m_state.m_viewTransformEnabled)
        return out;
    (void)painterMapPointViewTransform(&self->m_state.m_window,
                                       &self->m_state.m_viewport,
                                       pos, &out, true);
    return out;
}

XPoint XPainter_mapViewportToWindow(XPainter* self, const XPoint* pos)
{
    /* [按值返回 2026-11-25] 口径同 XPainter_mapWindowToViewport。 */
    XPoint out;
    if (pos)
        out = *pos;
    else
    {
        out.x = 0;
        out.y = 0;
    }
    if (!self || self->m_deviceKind == XPainterDevice_None || !pos)
        return out;
    if (!self->m_state.m_viewTransformEnabled)
        return out;
    (void)painterMapPointViewTransform(&self->m_state.m_window,
                                       &self->m_state.m_viewport,
                                       pos, &out, false);
    return out;
}

void XPainter_setViewTransform_static(const XRect* window,
                                      const XRect* viewport)
{
    if (!window || !viewport)
        return;
    g_xpainterViewWindow = *window;
    g_xpainterViewViewport = *viewport;
}

void XPainter_resetViewTransform_static(void)
{
    XRect zero;
    zero.x = 0;
    zero.y = 0;
    zero.width = 0;
    zero.height = 0;
    g_xpainterViewWindow = zero;
    g_xpainterViewViewport = zero;
}

void XPainter_refreshViewTransformViewportSize_static(int width, int height)
{
    /* 统一坐标变换的 resize 刷新入口：未激活时即时短路（现网 1:1 链
     * 零行为差异）；激活时只改视口宽高（原点由激活方维护），窗口侧
     * 逻辑尺寸不变。调用时机约束见 XWidget_applyWindowGeometry 注。 */
    if (!painterClassViewTransformActive())
        return;
    g_xpainterViewViewport.width = width;
    g_xpainterViewViewport.height = height;
}

XPoint XPainter_mapWindowToViewport_static(const XPoint* pos)
{
    /* [按值返回 2026-11-25] 原 bool(pos, XPoint* out)：未激活输出本就等于
     * 输入（恒等），故直接返回该点。 */
    XPoint out;
    if (pos)
        out = *pos;
    else
    {
        out.x = 0;
        out.y = 0;
    }
    if (!pos || !painterClassViewTransformActive())
        return out;
    (void)painterMapPointViewTransform(&g_xpainterViewWindow,
                                       &g_xpainterViewViewport,
                                       pos, &out, true);
    return out;
}

XPoint XPainter_mapViewportToWindow_static(const XPoint* pos)
{
    /* [按值返回 2026-11-25] 口径同上（恒等契约）。 */
    XPoint out;
    if (pos)
        out = *pos;
    else
    {
        out.x = 0;
        out.y = 0;
    }
    if (!pos || !painterClassViewTransformActive())
        return out;
    (void)painterMapPointViewTransform(&g_xpainterViewWindow,
                                       &g_xpainterViewViewport,
                                       pos, &out, false);
    return out;
}
#endif /* XPAINTER_VIEW_TRANSFORM_ON */

void XPainter_setOpacity(XPainter* self, float opacity)
{
    float oldOpacity;
    if (!self || self->m_deviceKind == XPainterDevice_None) return;
    /* qBound(0, qMin(1, NaN)) 的 Qt 6.8 结果为 0。 */
    if (isnan(opacity)) opacity = 0.0f;
    if (opacity < 0.0f) opacity = 0.0f;
    if (opacity > 1.0f) opacity = 1.0f;
    oldOpacity = self->m_state.m_opacity;
    if (opacity == oldOpacity)
        return;
    self->m_state.m_opacity = opacity;
    painterRecord_opacity(self);
}

float XPainter_opacity(const XPainter* self)
{
    /* QPainter::opacity() 在未激活时返回默认不透明度 1.0；空指针
       保护也采用该默认值，避免把无效对象误报为完全透明。 */
    return self ? self->m_state.m_opacity : 1.0f;
}

void XPainter_setCompositionMode(XPainter* self, XPainterCompositionMode mode)
{
    /* 对标 QPainter::setCompositionMode（Qt 6.8 qpainter.cpp:2324-2333）：
       绘制器未激活时 qWarning 提示后 return；本实现此前静默忽略。 */
    if (!self || self->m_deviceKind == XPainterDevice_None)
    {
        XPrintf("[XPainter] QPainter::setCompositionMode: Painter not "
                "active\n");
        return;
    }
    /* XImage 软件后端覆盖 Qt 6.8 的全部 38 个合成模式；枚举范围
       之外的值保持原状态。RasterOp 对完整 ARGB32 像素逐位运算。 */
    if (mode < XPainterCompositionMode_SourceOver ||
        mode > XPainterCompositionMode_RasterOp_NotDestination)
        return;
    if (mode == self->m_state.m_compositionMode)
        return;
    self->m_state.m_compositionMode = mode;
    painterRecord_compositionMode(self);
}

XPainterCompositionMode XPainter_compositionMode(const XPainter* self)
{
    return self ? self->m_state.m_compositionMode
                : XPainterCompositionMode_SourceOver;
}

#if XPAINTER_RENDERHINT_ON
void XPainter_setRenderHint(XPainter* self, XPainterRenderHint hint,
                            bool enabled)
{
    /* 对标 QPainter::setRenderHint（Qt 6.8 qpainter.cpp:6866-6873）：
       绘制器未激活时 qWarning 提示后 return；本实现此前静默忽略，
       调用方无从得知提示未生效。 */
    if (!self || self->m_deviceKind == XPainterDevice_None)
    {
        XPrintf("[XPainter] QPainter::setRenderHint: Painter must be "
                "active to set rendering hints\n");
        return;
    }
    if (enabled)
        self->m_state.m_renderHints |= (XPainterRenderHints)hint;
    else
        self->m_state.m_renderHints &= ~((XPainterRenderHints)hint);
    painterRecord_renderHints(self);
}

void XPainter_setRenderHints(XPainter* self, XPainterRenderHints hints,
                             bool enabled)
{
    if (!self || self->m_deviceKind == XPainterDevice_None)
    {
        XPrintf("[XPainter] QPainter::setRenderHint: Painter must be "
                "active to set rendering hints\n");
        return;
    }
    if (enabled)
        self->m_state.m_renderHints |= hints;
    else
        self->m_state.m_renderHints &= ~hints;
    painterRecord_renderHints(self);
}

XPainterRenderHints XPainter_renderHints(const XPainter* self)
{
    return (self && self->m_deviceKind != XPainterDevice_None)
               ? self->m_state.m_renderHints
               : 0u;
}

bool XPainter_testRenderHint(const XPainter* self, XPainterRenderHint hint)
{
    XPainterRenderHints mask = (XPainterRenderHints)hint;
    /* Qt 6.8 QPainter::testRenderHint() 在头文件中直接返回
       bool(renderHints() & hint)：组合掩码只需命中任一位，零掩码自然为假。 */
    return self && self->m_deviceKind != XPainterDevice_None &&
           (self->m_state.m_renderHints & mask) != 0u;
}
#endif /* XPAINTER_RENDERHINT_ON */

#if XPAINTER_LAYOUT_DIRECTION_ON
void XPainter_setLayoutDirection(XPainter* self,
                                 XPainterLayoutDirection direction)
{
    /* Qt 6.8 的 QPainter 在 begin() 前没有 QPainterState；未激活调用
       会被忽略，end() 后同样回到 fakeState 的 Auto。 */
    if (!self || self->m_deviceKind == XPainterDevice_None)
        return;
    if (direction < XPainterLayoutDirection_LeftToRight ||
        direction > XPainterLayoutDirection_Auto)
        direction = XPainterLayoutDirection_Auto;
    self->m_state.m_layoutDirection = direction;
}

XPainterLayoutDirection XPainter_layoutDirection(const XPainter* self)
{
    /* Qt returns Auto when no QPainterState exists; XPainter's inactive
       device marker is the equivalent state check. */
    return (self && self->m_deviceKind != XPainterDevice_None)
               ? self->m_state.m_layoutDirection
               : XPainterLayoutDirection_Auto;
}
#endif /* XPAINTER_LAYOUT_DIRECTION_ON */

#if XPAINTER_TEXTLAYOUT_ON
/** @brief 单行文本布局范围（drawTextRect 内部使用）。 */
typedef struct PainterTextLine
{
    const char* m_start;   /**< 行首字节。 */
    const char* m_end;     /**< 行尾字节（排他）。 */
    int m_charCount;       /**< 该行字形数。 */
} PainterTextLine;

/** @brief 行缓冲超限扩容（对标 Qt：QTextLayout 的行数没有固定上限）。
 *  @details 需要 required 个行槽而当前容量不足时，按双倍容量扩容：
 *           首次从栈缓冲切换到堆时以 XMemory 体系分配并拷贝既有行，
 *           之后走 XRealloc_System 扩容；分配失败返回 false 且不改动
 *           已有缓冲（零副作用），由调用方释放并回滚。
 *  @param lines 当前缓冲指针（栈或堆），成功后更新为最新缓冲。
 *  @param stackLines 调用方栈上缓冲，用于识别"尚未切堆"状态。
 *  @param capacity 当前容量（槽位），成功后更新。
 *  @param required 需要的最小槽位数。
 *  @return 容量足够（含已扩容）返回 true；内存不足返回 false。 */
static bool painterTextLinesEnsure(PainterTextLine** lines,
                                   PainterTextLine* stackLines,
                                   int* capacity, int required)
{
    int newCapacity;
    PainterTextLine* grown;
    if (!lines || !stackLines || !capacity)
        return false;
    if (required <= *capacity)
        return true;
    newCapacity = *capacity * 2;
    if (newCapacity < required) newCapacity = required;
    grown = (PainterTextLine*)XRealloc_System(
        (*lines == stackLines) ? NULL : *lines,
        (size_t)newCapacity * sizeof(*grown));
    if (!grown) return false;
    if (*lines == stackLines)
        XMemcpy(grown, stackLines, (size_t)*capacity * sizeof(*grown));
    *lines = grown;
    *capacity = newCapacity;
    return true;
}

/** @brief 统计 [start,end) 内 UTF-8 字形数量。 */
static int painterCountChars(const char* start, const char* end)
{
    int count = 0;
    const char* p = start;
    while (p < end)
    {
        uint32_t cp = painter8x16DecodeNext(&p);
        if (cp == 0u)
            break;
        ++count;
    }
    return count;
}

/** @brief 取助记键处理模式（0 不处理，1 显示下划线，2 仅隐藏）。 */
static int painterMnemonicMode(uint32_t flags)
{
    if ((flags & XPAINTER_TEXT_SHOW_MNEMONIC) != 0u)
        return 1;
    if ((flags & XPAINTER_TEXT_HIDE_MNEMONIC) != 0u)
        return 2;
    return 0;
}

#if XPAINTER_LAYOUT_DIRECTION_ON
/** @brief 判断码点是否属于常见强 RTL 文字区间。 */
static bool painterCodepointIsRTL(uint32_t cp)
{
    return (cp >= 0x0590u && cp <= 0x08ffu) ||
           (cp >= 0xfb1du && cp <= 0xfdffu) ||
           (cp >= 0xfe70u && cp <= 0xfeffu) ||
           (cp >= 0x10800u && cp <= 0x10fffu);
}

/** @brief first-strong 方向判定（对标 Qt QString::isRightToLeft 的
 *         QtPrivate::isRightToLeft：按序扫描，首个强方向字符定全局——
 *         先遇强 L 返回 false，先遇强 R/AL 返回 true，扫完维持 LTR
 *         缺省。旧实现「含任一强 RTL 即 RTL」使前 L 后 R 的混合文本
 *         对齐侧与 Qt 相反）。 */
static bool painterTextHasRTL(const char* utf8)
{
    const char* p = utf8;
    if (!p)
        return false;
    while (*p != '\0')
    {
        uint32_t cp = painter8x16DecodeNext(&p);
        if (cp == 0u)
            break;
        if (painterCodepointIsRTL(cp))
            return true;
        /* 强 LTR：Latin/Cyrillic/Greek/Armenian 常用区——先遇即判 LTR。 */
        if ((cp >= 0x0041u && cp <= 0x005Au) ||
            (cp >= 0x0061u && cp <= 0x007Au) ||
            (cp >= 0x00C0u && cp <= 0x024Fu) ||
            (cp >= 0x0370u && cp <= 0x04FFu) ||
            (cp >= 0x0531u && cp <= 0x058Fu) ||
            (cp >= 0x1E00u && cp <= 0x1FFFu) ||
            (cp >= 0x2C60u && cp <= 0x2C7Fu))
            return false;
    }
    return false;
}
#endif /* XPAINTER_LAYOUT_DIRECTION_ON */

/**
 * @brief 计算一行点阵文本的像素宽度（含制表符展开与助记键配对）。
 * @note  mnemonicMode 为 0 时按字面字符计算；1/2 时 '&x'/'&&' 仅占一个字形位。
 */
static int painterTextLinePixelWidth(const XFont* font,
                                     const PainterBitmapFontTable* table,
                                     float scale, const char* start,
                                     const char* end, int charW, bool expandTabs,
                                     int mnemonicMode)
{
    int col = 0;
    int width = 0;
    const char* p = start;
    while (p < end)
    {
        const char* next = p;
        uint32_t cp = painter8x16DecodeNext(&next);
        if (cp == 0u)
            break;
        if (mnemonicMode != 0 && cp == '&')
        {
            const char* following = next;
            uint32_t fc = (following < end)
                              ? painter8x16DecodeNext(&following)
                              : 0u;
            ++col;
            width += painterCodepointAdvance(font, table, scale, fc);
            if (fc != 0u)
                p = following;   /* 转义对：&x 或 && 只占一个字形位 */
            else
                p = next;        /* 行尾孤立 & 按字面一个字形 */
            continue;
        }
        if (expandTabs && cp == '\t')
        {
            int adv = 8 - (col % 8);
            col += adv;
            width += adv * charW;
        }
        else
        {
            ++col;
            width += painterCodepointAdvance(font, table, scale, cp);
        }
        p = next;
    }
    return width;
}

/** @brief [像素断行 2026-10-07] 超宽断行：词边界回退（行尾空白不进本行、
 *         下一行跳过空格串——Qt WordWrap 缺省不含行尾空格）或硬断
 *         （WrapAnywhere/强制两端对齐/无空格可退）。当前字形经
 *         *p = charStart 留待下一行重新处理；行首单字形即超宽的防呆
 *         由调用方 lineStart < charStart 判据保证。
 *  @return false=行缓冲扩容失败（OOM，零副作用，调用方回滚）。 */
static bool xpainterWrapBreakLine(XPainter* self,
                                  const PainterBitmapFontTable* table,
                                  float scale, int charW,
                                  bool expandTabs, int mnemonicMode,
                                  PainterTextLine** lines,
                                  PainterTextLine* stackLines, int* lineCap,
                                  int* lineCount, const char** lineStart,
                                  const char** p, const char* charStart,
                                  int* curWidth, int* curCount, int* col,
                                  bool wrap, bool wrapAnywhere)
{
    const char* start = *lineStart;
    if (wrap && !wrapAnywhere)
    {
        const char* q = start;
        const char* nonSpaceEnd = NULL;
        const char* afterSpaces = NULL;
        while (q < charStart)
        {
            uint32_t cc = painter8x16DecodeNext(&q);
            if (cc == 0u)
                break;
            if (cc == ' ')
                afterSpaces = q;
            else
                nonSpaceEnd = q;
        }
        if (nonSpaceEnd && nonSpaceEnd > start)
        {
            const char* newStart = afterSpaces ? afterSpaces : nonSpaceEnd;
            if (!painterTextLinesEnsure(lines, stackLines, lineCap,
                                        *lineCount + 1))
                return false;
            (*lines)[*lineCount].m_start = start;
            (*lines)[*lineCount].m_end = nonSpaceEnd;
            (*lines)[*lineCount].m_charCount =
                painterCountChars(start, nonSpaceEnd);
            ++(*lineCount);
            *lineStart = newStart;
            *p = charStart; /* 当前字形留待下一行处理 */
            *curWidth = painterTextLinePixelWidth(&self->m_state.m_font,
                                                  table, scale, newStart,
                                                  charStart, charW,
                                                  expandTabs, mnemonicMode);
            *curCount = painterCountChars(newStart, charStart);
            *col = *curCount;
            return true;
        }
    }
    if (!painterTextLinesEnsure(lines, stackLines, lineCap, *lineCount + 1))
        return false;
    (*lines)[*lineCount].m_start = start;
    (*lines)[*lineCount].m_end = charStart;
    (*lines)[*lineCount].m_charCount = painterCountChars(start, charStart);
    ++(*lineCount);
    *lineStart = charStart;
    *p = charStart;
    *curWidth = 0;
    *curCount = 0;
    *col = 0;
    return true;
}

/** @brief 画删除线/上划线条（对标 Qt drawTextItemDecoration 的
 *         StrikeOut/OverLine 三线之一；下划线已在本函数同点实现）。
 *         条覆盖本字形区间 [x, x+advance)——推进前调用，宽=真实
 *         步进；y 位置随基线与字高推算，与 Qt 装饰线同口径。 */
static void painterDrawStrikeOverline(XPainter* self, int x, int advance,
                                      int baselineY, uint32_t color,
                                      const PainterBitmapFontTable* table,
                                      float scale)
{
    int ascent = painter8x16Metric(table ? table->m_ascent : 0, scale);
    if (advance <= 0)
        return;
    if (XFont_strikeOut(&self->m_state.m_font))
    {
        XRect sr;
        sr.x = x;
        sr.y = baselineY - ascent / 2;
        sr.width = advance;
        sr.height = painter8x16Metric(1, scale);
        XPainter_fillRect(self, &sr, color);
    }
    if (XFont_overline(&self->m_state.m_font))
    {
        XRect orr;
        orr.x = x;
        orr.y = baselineY - ascent;
        orr.width = advance;
        orr.height = painter8x16Metric(1, scale);
        XPainter_fillRect(self, &orr, color);
    }
}

#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
/** @brief 该码点能否构建出轮廓字形（缺字 / 轮廓面不可用的判定）。
 *  @details 只在 GPU 字形路径失败后调用（冷路径）：一次 build 的成本远小于
 *           一次整帧降级，用它区分「GPU 做不到」与「这个字根本不存在」。
 *  @param  font  当前画笔字体（借用）。
 *  @param  cp    Unicode 码点。
 *  @param  scale 字形缩放。
 *  @return 可构建返回 true；缺字或轮廓面不可用返回 false。 */
static bool painterOutlineGlyphBuildable(const XFont* font, uint32_t cp,
                                         float scale)
{
    const XFontFace* face;
    XPainterPath path;
    XFontOutlineGlyphMetrics metrics;
    bool ok;
#if XFONT_GLYPH_ALPHA_CACHE_ON && XFONT_GLYPH_ALPHA_CACHE_ENTRIES > 0 &&     XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
    uint32_t scaleKey = 0u;
#endif
    if (!font || !(face = XFont_face(font)))
        return false;
#if XFONT_GLYPH_ALPHA_CACHE_ON && XFONT_GLYPH_ALPHA_CACHE_ENTRIES > 0 &&     XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
    /* [2026-11-23 性能] 原实现**每个字形每帧完整走一遍字库解码**
       （painterOutlineBuildPath + 立即 deinit）只为回答「能不能画」——
       GPU 文本循环里它先于 painterGpuDrawOutlineGlyph 调用，等于每字形
       每帧多付一次 FreeType charstring 解释（采样归因合计 ~28% CPU）。
       灰度图缓存有条目 ⇒ 该字形已被成功光栅化过（含负缓存）⇒ 直接
       判可构建，零字库访问。 */
    if (face && face->m_family && face->m_family[0] && scale > 0.0f &&
        isfinite(scale))
    {
        scaleKey = painterOutlineCacheKey(
            scale, XFont_italic(font), false,
            painterBoldTierForWeight(XFont_weight(font)),
            painterGlyphHintTier(face, scale));
        if (scaleKey != 0u &&
            painterGlyphAlphaCacheFind(face, cp, scaleKey, 0, 0))
            return true;
    }
#endif
    XMemset(&metrics, 0, sizeof(metrics));
    ok = painterOutlineBuildPath(face, font, cp, scale, 0.0f, 0.0f, &path,
                                 &metrics,
                                 XFont_italic(font)
                                     ? XPAINTER_SYNTHETIC_ITALIC_SHEAR : 0.0f,
                                 false);
    if (ok)
        XPainterPath_deinit(&path);
#if XFONT_GLYPH_ALPHA_CACHE_ON && XFONT_GLYPH_ALPHA_CACHE_ENTRIES > 0 &&     XFONT_OUTLINE_CACHE_ON && XFONT_OUTLINE_CACHE_ENTRIES > 0
    else if (scaleKey != 0u)
    {
        /* 负缓存：缺字形每帧也会被问到一次（调用方随后走 advance
           兜底），存 1x1 零覆盖 + 零度量。 */
        static const uint8_t zeroCoverage = 0u;
        PainterGlyphAlphaCacheEntry* slot = painterGlyphAlphaCacheSlot();
        if (slot)
            painterGlyphAlphaCacheStore(slot, face, cp, scaleKey, &metrics,
                                        0, 0, 0, 0, 1, 1, &zeroCoverage);
    }
#endif
    return ok;
}
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */

/** @brief 绘制一个字形（control 仅占位不画），underline 时画下划线。 */
static int painterDrawCodepoint(XPainter* self,
                                 const PainterBitmapFontTable* table,
                                 float scale, int x, int baselineY,
                                 uint32_t cp, uint32_t color,
                                 bool underline,
                                 void* outlinePath)
{
#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
    if (table && table->m_bpp == 0)
    {
        XFontOutlineGlyphMetrics metrics;
        int advance;
        bool drawn;
        XMemset(&metrics, 0, sizeof(metrics));
#if XPLATFORMINTEGRATION_ON && XGPU_ON
        if (self->m_gpuActive)
        {
            int deviceX = x;
            int deviceY = baselineY;
            XMemset(&metrics, 0, sizeof(metrics));
            if (painterGpuTextDevicePoint(self, x, baselineY,
                                          &deviceX, &deviceY) &&
                painterGpuDrawOutlineGlyph(self, deviceX, deviceY, cp, color,
                                           scale, &metrics))
            {
                advance = metrics.advance > 0
                              ? painter8x16Metric(metrics.advance, scale)
                              : painterOutlineGlyphAdvance(
                                    &self->m_state.m_font, cp, table, scale);
                if (underline)
                {
                    XRect r;
                    r.x = x;
                    r.y = baselineY + painter8x16Metric(table->m_descent,
                                                        scale);
                    r.width = advance;
                    r.height = painter8x16Metric(1, scale);
                    XPainter_fillRect(self, &r, color);
                }
                painterDrawStrikeOverline(self, x, advance, baselineY,
                                          color, table, scale);
                return advance +
                       painterFontExtraAdvance(&self->m_state.m_font,
                                               advance, cp);
            }
            /* GPU 字形失败分两类，处置必须分开（2026-10-31 用户实测「按钮
               整枚空白」根修）：
               ① GPU 做不到（图集/裁剪/驱动侧）→ 整帧降级后由下方软件
                  路径补画本字形，代价大但正确；
               ② **字形本身构建不出来**（字库无该码点、轮廓面不可用）→
                  整帧降级毫无意义，而且会在每一帧按同一位置重演：实测
                  U+25B6（▶）在点阵紧凑字库中不存在、被分配到 outline
                  路径后恒失败 → 每次绘制都触发 painterGpuFallback →
                  该窗口再没有出过新帧，表现就是「按钮整枚空白、输出区
                  也一起空」（同一帧后续内容全部丢失）。
                  处置对齐点阵路径的缺字口径：按空字形跳过、advance 照推，
                  绝不降级整帧。 */
            if (!painterOutlineGlyphBuildable(&self->m_state.m_font, cp,
                                              scale))
            {
                static int d1 = 0;
                if (d1++ < 12)
                    fprintf(stderr, "[GX] skip unbuildable cp=U+%04X\n",
                            (unsigned)cp);
                {
                    int blankAdvance =
                        painterOutlineGlyphAdvance(&self->m_state.m_font, cp,
                                                   table, scale);
                    painterDrawStrikeOverline(self, x, blankAdvance,
                                              baselineY, color, table, scale);
                    return blankAdvance +
                           painterFontExtraAdvance(&self->m_state.m_font,
                                                   blankAdvance, cp);
                }
            }
            /* GPU 做不到：整帧降级后由下方软件路径补画本字形。 */
            painterGpuFallback(self);
        }
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */
        drawn = painterDrawOutlineGlyph(self, x, baselineY, cp, color, scale,
                                        &metrics, (XPainterPath*)outlinePath);
        advance = drawn && metrics.advance > 0
                      ? painter8x16Metric(metrics.advance, scale)
                      : painterOutlineGlyphAdvance(&self->m_state.m_font, cp,
                                                   table, scale);
        if (underline)
        {
            XRect r;
            r.x = x;
            r.y = baselineY + painter8x16Metric(table->m_descent, scale);
            r.width = advance;
            r.height = painter8x16Metric(1, scale);
            XPainter_fillRect(self, &r, color);
        }
        painterDrawStrikeOverline(self, x, advance, baselineY, color,
                                  table, scale);
        return advance + painterFontExtraAdvance(&self->m_state.m_font,
                                                 advance, cp);
    }
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */
    unsigned char glyphData[XFONT_BITMAP_MAX_HEIGHT *
                             XFONT_BITMAP_MAX_ROW_BYTES];
    XFontGlyphDsc dsc;
    PainterBitmapFontTable glyphTable;
    if (cp < 0x20u)
        return painter8x16Metric(table ? table->m_width : 0, scale);
    glyphTable = *table;
    if (!painterLoadGlyph(&self->m_state.m_font, cp, &glyphTable, &dsc,
                          glyphData, sizeof(glyphData)))
        return painter8x16Metric(table ? table->m_width : 0, scale);
    painter8x16DrawGlyphScaled(self, x, baselineY, color, glyphData, scale,
                               &glyphTable, &dsc);
    if (underline)
    {
        XRect r;
        r.x = x;
        r.y = baselineY + painter8x16Metric(table->m_descent, scale);
        r.width = painter8x16Metric(table->m_width, scale);
        r.height = painter8x16Metric(1, scale);
        XPainter_fillRect(self, &r, color);
    }
    {
        int advance = painter8x16GlyphAdvance(&dsc, table, scale);
        painterDrawStrikeOverline(self, x, advance, baselineY, color,
                                  table, scale);
        return advance + painterFontExtraAdvance(&self->m_state.m_font,
                                                 advance, cp);
    }
}

/** @brief 用当前字体绘制一段 UTF-8 运行段（仅单行，不做换行）。 */
static void painterDrawTextRun(XPainter* self,
                               const PainterBitmapFontTable* table, float scale,
                               int x, int baselineY,
                               const char* start, const char* end,
                               uint32_t color,
                               bool expandTabs, int justifyExtra,
                               int mnemonicMode,
                               void* outlinePath)
{
    const char* p = start;
    int col = 0;
    int spaces = 0;
    int spaceBonus = 0;
    int spaceRem = 0;
    int spaceDrawn = 0;

    if (justifyExtra > 0)
    {
        const char* q = start;
        while (q < end)
        {
            const char* nq = q;
            uint32_t cq = painter8x16DecodeNext(&nq);
            if (cq == 0u)
                break;
            if (cq == ' ')
                ++spaces;
            q = nq;
        }
        if (spaces > 0)
        {
            spaceBonus = justifyExtra / spaces;
            spaceRem = justifyExtra % spaces;
        }
    }

    while (p < end)
    {
        const char* next = p;
        uint32_t cp = painter8x16DecodeNext(&next);
        if (cp == 0u)
            break;

        if (mnemonicMode != 0 && cp == '&')
        {
            const char* following = next;
            uint32_t fc = (following < end)
                              ? painter8x16DecodeNext(&following)
                              : 0u;
            if (fc != 0u)
            {
                if (fc == '&')
                {
                    x += painterDrawCodepoint(self, table, scale, x, baselineY,
                                              '&', color, false, outlinePath);
                    ++col;
                    p = following;
                    continue;
                }
                x += painterDrawCodepoint(self, table, scale, x, baselineY,
                                          fc, color, mnemonicMode == 1,
                                          outlinePath);
                ++col;
                p = following;
                continue;
            }
        }

        if (expandTabs && cp == '\t')
        {
            int adv = 8 - (col % 8);
            x += adv * painter8x16Metric(table->m_width, scale);
            col += adv;
            p = next;
            continue;
        }
        if (cp == ' ' && justifyExtra > 0 && spaces > 0)
        {
            x += spaceBonus + (spaceDrawn < spaceRem ? 1 : 0);
            ++spaceDrawn;
        }
        /* 删除线/上划线改在 painterDrawCodepoint 内与 underline 同点
         * 绘制（推进前 x、真实 advance；[几何修复 2026-10-07] 原先在
         * 推进后画、宽取表 'M' 宽，每条错位一个字形且末字形后多一条
         * 出界条）。 */
        x += painterDrawCodepoint(self, table, scale, x, baselineY,
                                  cp, color,
                                  XFont_underline(&self->m_state.m_font),
                                  outlinePath);
        ++col;
        p = next;
    }
}

bool XPainter_drawTextRect(XPainter* self, const XRect* rect, uint32_t flags,
                           const char* utf8, uint32_t color)
{
    PainterBitmapFontTable table;
    float scale;
    int charW;
    int curWidth; /* 当前行像素宽（与 painterTextLinePixelWidth 同口径） */
    int col;      /* 当前行列号（制表位推进用） */
    int lineCap;
    PainterTextLine stackLines[64];
    PainterTextLine* lines = stackLines;
    int lineCount = 0;
    const char* lineStart;
    const char* p;
    int curCount;
    int i;
    int lineH;
    int ascent;
    int totalH;
    int yTop;
    bool wrap;
    bool wrapAnywhere;
    bool singleLine;
    bool expandTabs;
#if XPAINTER_CLIP_ON
    bool doClip;
    bool restoreClip;
#endif /* XPAINTER_CLIP_ON */
    bool isRTL;
    bool visualLeft;
    bool visualRight;
    int mnemonicMode;
    void* reusableOutlinePath = NULL;
    bool outlinePathInitialized = false;
#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
    XPainterPath outlinePathStorage;
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */

    if (!self || self->m_deviceKind == XPainterDevice_None)
        return false;
    if (!rect || rect->width <= 0 || rect->height <= 0)
        return true;
    if (!utf8 || utf8[0] == '\0')
        return true;
    if ((flags & XPAINTER_TEXT_DONT_PRINT) != 0u)
        return true;

    table = painterBitmapFont(&self->m_state.m_font);
    scale = painterBitmapScaleForTable(&self->m_state.m_font, &table);
    charW = painter8x16Metric(table.m_width, scale);
    /* Qt 在没有可用字体引擎时仍将文本绘制视为成功的空操作。远端
       XFont 配置允许关闭所有内置 provider，此时度量为零；先退出可
       避免后续布局宽度除零，并保持设备状态不变。 */
    if (table.m_width <= 0 || table.m_height <= 0 || charW <= 0)
        return true;
    lineCap = (int)(sizeof(stackLines) / sizeof(stackLines[0]));
    wrap = (flags & XPAINTER_TEXT_WORD_WRAP) != 0u;
    wrapAnywhere = (flags & XPAINTER_TEXT_WRAP_ANYWHERE) != 0u;
    /* Qt 只有显式启用 WordWrap/WrapAnywhere（或强制两端对齐）时才
       将布局宽度传给 QTextLayout；普通 drawTextRect 保持单行并交给
       默认裁剪处理溢出文本。[像素断行 2026-10-07] 断行判据从
       『字符数×'M'宽』改为逐字形像素步进累计（比例轮廓字体平均步进
       ≠'M' 宽，旧口径系统性提前断行/溢出截字）。 */
    singleLine = (flags & XPAINTER_TEXT_SINGLE_LINE) != 0u;
    isRTL = false;
    if ((flags & XPAINTER_TEXT_FORCE_RIGHT_TO_LEFT) != 0u)
        isRTL = true;
    else if ((flags & XPAINTER_TEXT_FORCE_LEFT_TO_RIGHT) == 0u)
    {
#if XPAINTER_LAYOUT_DIRECTION_ON
        if (self->m_state.m_layoutDirection ==
            XPainterLayoutDirection_RightToLeft)
            isRTL = true;
        else if (self->m_state.m_layoutDirection ==
                 XPainterLayoutDirection_Auto)
            isRTL = painterTextHasRTL(utf8);
#endif /* XPAINTER_LAYOUT_DIRECTION_ON */
    }
    visualLeft = (flags & XPAINTER_TEXT_ALIGN_LEFT) != 0u;
    visualRight = (flags & XPAINTER_TEXT_ALIGN_RIGHT) != 0u;
    if (!visualLeft && !visualRight &&
        (flags & XPAINTER_TEXT_ALIGN_HCENTER) == 0u)
        visualLeft = true; /* Qt visualAlignment 默认补 AlignLeft。 */
    if (isRTL && (flags & XPAINTER_TEXT_ALIGN_ABSOLUTE) == 0u)
    {
        bool alignSwap = visualLeft;
        visualLeft = visualRight;
        visualRight = alignSwap;
    }
    expandTabs = (flags & XPAINTER_TEXT_EXPAND_TABS) != 0u;
    expandTabs = expandTabs &&
                 ((visualLeft && !isRTL) || (visualRight && isRTL));
    mnemonicMode = painterMnemonicMode(flags);

    /* 默认裁剪到布局矩形（TextDontClip 除外）；内部用 save/restore 恢复状态。 */
#if XPAINTER_CLIP_ON
    doClip = (flags & XPAINTER_TEXT_DONT_CLIP) == 0u;
    restoreClip = false;
    if (doClip && XPainter_save(self))
    {
        XPainter_setClipRect(self, rect, XPainterClipOperation_IntersectClip);
        restoreClip = true;
    }
#endif /* XPAINTER_CLIP_ON */

    lineStart = utf8;
    p = utf8;
    curCount = 0;
    curWidth = 0;
    col = 0;
    /* 行缓冲动态容量（对标 Qt：QTextLayout 行数无固定上限）：行数超过
       栈缓冲时经 painterTextLinesEnsure 扩容，不再静默丢弃。 */
    while (*p != '\0')
    {
        const char* charStart = p;
        uint32_t cp = painter8x16DecodeNext(&p);
        int step;
        bool breakable;
        if (cp == 0u)
            break;
        if (cp == '\n')
        {
            if (singleLine)
            {
                /* TextSingleLine：换行当作空格处理，不拆分。 */
                ++curCount;
                continue;
            }
            if (!painterTextLinesEnsure(&lines, stackLines, &lineCap,
                                        lineCount + 1))
                goto textLayoutOOM;
            lines[lineCount].m_start = lineStart;
            lines[lineCount].m_end = charStart;
            lines[lineCount].m_charCount = curCount;
            ++lineCount;
            lineStart = p;
            curCount = 0;
            curWidth = 0;
            col = 0;
            continue;
        }
        /* 逐字形像素步进（与 painterTextLinePixelWidth 同口径：
           助记键对 '&x' 计一步、制表符按 8 列制表位展开）。 */
        if (mnemonicMode != 0 && cp == '&')
        {
            uint32_t fc = (*p != '\0') ? painter8x16DecodeNext(&p) : 0u;
            step = painterCodepointAdvance(&self->m_state.m_font, &table,
                                           scale, fc);
            ++col;
            ++curCount; /* 转义对记一个字形位 */
            breakable = fc != 0u && fc != ' ';
            if (breakable && curWidth + step > rect->width && !singleLine &&
                (wrap || wrapAnywhere ||
                 (flags & XPAINTER_TEXT_JUSTIFICATION_FORCED) != 0u) &&
                lineStart < charStart)
            {
                /* 超宽断行（见下方主分支同款回退/硬断逻辑）。 */
                if (!xpainterWrapBreakLine(self, &table, scale,
                                           charW, expandTabs, mnemonicMode,
                                           &lines, stackLines, &lineCap,
                                           &lineCount, &lineStart, &p,
                                           charStart, &curWidth, &curCount,
                                           &col, wrap, wrapAnywhere))
                    goto textLayoutOOM;
            }
            curWidth += step;
            continue;
        }
        if (expandTabs && cp == '\t')
        {
            int adv = 8 - (col % 8);
            step = adv * charW;
            col += adv;
        }
        else
        {
            step = painterCodepointAdvance(&self->m_state.m_font, &table,
                                           scale, cp);
            ++col;
        }
        ++curCount;
        breakable = cp != ' ';
        if (breakable && curWidth + step > rect->width && !singleLine &&
            (wrap || wrapAnywhere ||
             (flags & XPAINTER_TEXT_JUSTIFICATION_FORCED) != 0u) &&
            lineStart < charStart)
        {
            if (!xpainterWrapBreakLine(self, &table, scale,
                                       charW, expandTabs, mnemonicMode,
                                       &lines, stackLines, &lineCap,
                                       &lineCount, &lineStart, &p,
                                       charStart, &curWidth, &curCount,
                                       &col, wrap, wrapAnywhere))
                goto textLayoutOOM;
        }
        curWidth += step;
    }
    if (lineStart < p)
    {
        if (!painterTextLinesEnsure(&lines, stackLines, &lineCap,
                                    lineCount + 1))
            goto textLayoutOOM;
        lines[lineCount].m_start = lineStart;
        lines[lineCount].m_end = p;
        lines[lineCount].m_charCount = curCount;
        ++lineCount;
    }
    if (lineCount == 0)
    {
        if (lines != stackLines)
            XFree_System(lines);
#if XPAINTER_CLIP_ON
        if (restoreClip)
            XPainter_restore(self);
#endif /* XPAINTER_CLIP_ON */
        return true;
    }

    lineH = painter8x16Metric(table.m_height, scale);
    ascent = painter8x16Metric(table.m_ascent, scale);
    totalH = lineCount * lineH;

    if ((flags & XPAINTER_TEXT_ALIGN_VCENTER) != 0u)
        yTop = rect->y + (rect->height - totalH) / 2;
    else if ((flags & XPAINTER_TEXT_ALIGN_BOTTOM) != 0u)
        yTop = rect->y + rect->height - totalH;
    else
        yTop = rect->y; /* 默认顶对齐 */

#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
    if (table.m_bpp == 0)
    {
        XPainterPath_init(&outlinePathStorage);
        reusableOutlinePath = &outlinePathStorage;
        outlinePathInitialized = true;
    }
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */
    for (i = 0; i < lineCount; ++i)
    {
        int lineW = painterTextLinePixelWidth(&self->m_state.m_font, &table,
                                              scale, lines[i].m_start,
                                              lines[i].m_end, charW,
                                              expandTabs, mnemonicMode);
        int justifyExtra = 0;
        int x = rect->x;
        int baselineY = yTop + ascent;

        if ((flags & XPAINTER_TEXT_ALIGN_JUSTIFY) != 0u &&
            (i < lineCount - 1 ||
             (flags & XPAINTER_TEXT_JUSTIFICATION_FORCED) != 0u) &&
            lineW < rect->width)
            justifyExtra = rect->width - lineW;

        if (visualRight)
            x = rect->x + rect->width - lineW;
        else if ((flags & XPAINTER_TEXT_ALIGN_HCENTER) != 0u)
            x = rect->x + (rect->width - lineW) / 2;

         painterDrawTextRun(self, &table, scale, x, baselineY,
                           lines[i].m_start, lines[i].m_end, color,
                           expandTabs, justifyExtra, mnemonicMode,
                           outlinePathInitialized ? reusableOutlinePath : NULL);
        yTop += lineH;
    }

#if XFONT_OUTLINE_ON && XPAINTER_PATH_ON
    if (outlinePathInitialized)
        XPainterPath_deinit(&outlinePathStorage);
#endif /* XFONT_OUTLINE_ON && XPAINTER_PATH_ON */

    if (lines != stackLines)
        XFree_System(lines);
#if XPAINTER_CLIP_ON
    if (restoreClip)
        XPainter_restore(self);
#endif /* XPAINTER_CLIP_ON */
    return true;

textLayoutOOM:
    /* 行缓冲扩容失败：释放堆缓冲并回滚裁剪状态，零副作用、无泄漏。 */
    if (lines != stackLines)
        XFree_System(lines);
#if XPAINTER_CLIP_ON
    if (restoreClip)
        XPainter_restore(self);
#endif /* XPAINTER_CLIP_ON */
    return false;
}

bool XPainter_drawTextRect_2(XPainter* self, const XRect* rect, uint32_t flags,
                              const char* utf8, uint32_t color, XRect* br)
{
    /* 对标 QPainter::drawText(const QRectF&, int, const QString&, QRectF*)
       （Qt 6.8 qpainter.cpp:5738-5755 + qpainter.h:288-296）：br 非空
       时回填「包住整段文本的包围矩形」——Qt 侧由 qt_format_text 与绘制
       同一次布局算出，与是否真正落笔无关；本实现复用
       XPainter_boundingRect 的同一口径（按对齐标志在给定矩形内定位）。
       旧入口 XPainter_drawTextRect 无 br 出参，Qt 侧对应能力由
       XPainter_boundingRect 单独提供（能力拆分）。 */
    if (br)
        XPainter_boundingRect(self, rect, (int)flags, utf8, br);
    return XPainter_drawTextRect(self, rect, flags, utf8, color);
}
#endif /* XPAINTER_TEXTLAYOUT_ON */

/* ==================== Task 2.11：路径裁剪与文本包围矩形 ============== */

#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
/** @brief 计算路径元素集合的包围矩形（曲线按控制点+端点近似）。 */
static void xpainterPathBounds(const XPainterPath* path, XRect* out)
{
    float minX = 0.0f, minY = 0.0f, maxX = 0.0f, maxY = 0.0f;
    bool first = true;
    int i;
    XRect_init(out, 0, 0, 0, 0);
    if (!path || !out) return;
    for (i = 0; i < path->m_elementCount; ++i)
    {
        const XPainterPathElement* e = &path->m_elements[i];
        float pts[8];
        int n = 0;
        if (!e) continue;
        pts[n++] = e->m_x1; pts[n++] = e->m_y1;
        /* 仅曲线元素带控制点/终点坐标；LineTo 的 m_x2..m_y3 未初始化。 */
        if (e->m_type == XPainterPathElement_CurveTo ||
            e->m_type == XPainterPathElement_CurveToData)
        {
            pts[n++] = e->m_x2; pts[n++] = e->m_y2;
            pts[n++] = e->m_x3; pts[n++] = e->m_y3;
        }
        {
            int k;
            for (k = 0; k < n; k += 2)
            {
                if (first)
                {
                    minX = maxX = pts[k];
                    minY = maxY = pts[k + 1];
                    first = false;
                }
                else
                {
                    if (pts[k] < minX) minX = pts[k];
                    if (pts[k] > maxX) maxX = pts[k];
                    if (pts[k + 1] < minY) minY = pts[k + 1];
                    if (pts[k + 1] > maxY) maxY = pts[k + 1];
                }
            }
        }
    }
    if (first)
    {
        XRect_init(out, 0, 0, 0, 0);
        return;
    }
    XRect_init(out, (int)floorf(minX), (int)floorf(minY),
               (int)ceilf(maxX - minX), (int)ceilf(maxY - minY));
}

/* ========== 路径裁剪（B4：精确路径光栅裁剪） ========== */

/**
 * @brief      深拷贝路径（含元素数组与 fillRule）。
 * @param dst  目标路径（须已 init 或为零值结构）。
 * @param src  源路径；NULL/空路径把 dst 重置为空路径。
 * @return     成功返回 true；内存不足返回 false（dst 保持原内容）。
 */
static bool xpainterPathCopy(XPainterPath* dst, const XPainterPath* src)
{
    XPainterPathElement* elements;
    if (!dst) return false;
    if (dst == src) return true;
    if (!src || src->m_elementCount <= 0 || !src->m_elements)
    {
        XPainterPath_deinit(dst);
        XPainterPath_init(dst);
        return true;
    }
    elements = (XPainterPathElement*)XMalloc_System(
        sizeof(*elements) * (size_t)src->m_elementCount);
    if (!elements) return false;
    XMemcpy(elements, src->m_elements,
            sizeof(*elements) * (size_t)src->m_elementCount);
    XPainterPath_deinit(dst);
    *dst = *src;
    dst->m_elements = elements;
    dst->m_elementCapacity = src->m_elementCount;
    return true;
}

/**
 * @brief      判断路径是否为单个闭合的轴对齐矩形子路径。
 * @details    对标 Qt 对矩形路径的优化：QPainterPath 由 addRect 构造
 *             （MoveTo→LineTo×3→补线闭合）时，raster 引擎按矩形快路径
 *             处理裁剪。这里识别同一元素模式（4 条边各自水平/垂直且
 *             首尾闭合），命中时把裁剪退化为既有 clipRect 管线。
 * @return     是矩形子路径返回 true 并输出逻辑包围矩形。
 */
static bool painterClipPathIsRect(const XPainterPath* path, XRect* out)
{
    const XPainterPathElement* e;
    float px[5];
    float py[5];
    int i;
    if (!path || path->m_elementCount != 5 || !path->m_elements) return false;
    e = path->m_elements;
    if (e[0].m_type != XPainterPathElement_MoveTo) return false;
    for (i = 1; i < 5; ++i)
        if (e[i].m_type != XPainterPathElement_LineTo) return false;
    for (i = 0; i < 5; ++i)
    {
        px[i] = e[i].m_x1;
        py[i] = e[i].m_y1;
        if (i > 0 && (!isfinite(px[i]) || !isfinite(py[i]))) return false;
    }
    /* 首尾闭合 + 4 条边各自轴对齐（任意绕行方向/退化矩形均接受）。 */
    if (px[0] != px[4] || py[0] != py[4]) return false;
    for (i = 0; i < 4; ++i)
        if (px[i] != px[i + 1] && py[i] != py[i + 1]) return false;
    xpainterPathBounds(path, out);
    return true;
}

/**
 * @brief      释放状态中的裁剪路径并关闭精确路径裁剪标志。
 */
static void painterClipPathStateClear(XPainterState* state)
{
    if (!state) return;
    if (state->m_clipPath)
    {
        XPainterPath_deinit(state->m_clipPath);
        XFree_System(state->m_clipPath);
        state->m_clipPath = NULL;
    }
    state->m_hasClipPath = false;
}

void XPainter_setClipPath(XPainter* self, const XPainterPath* path,
                          XPainterClipOperation operation)
{
    XRect bounds;
    XRect rectBounds;
    bool rectFastPath = false;
    if (!self || self->m_deviceKind == XPainterDevice_None || !path) return;
    if (operation != XPainterClipOperation_NoClip &&
        operation != XPainterClipOperation_ReplaceClip &&
        operation != XPainterClipOperation_IntersectClip)
        operation = XPainterClipOperation_ReplaceClip;

    xpainterPathBounds(path, &bounds);
    /* 矩形快路径门控：轴对齐矩形子路径 + 无旋转/错切/透视的变换时，
       与 setClipRect(包围盒) 逐位一致，直接走既有 clipRect 管线
       （span/blit/GPU scissor 等全部快速路径保持可用，零掩码开销）。 */
    if (painterClipPathIsRect(path, &rectBounds))
    {
        XImageTransform transform;
        if (painterEffectiveTransform(&self->m_state, &transform) &&
            fabsf(transform.m12) < 1.0e-6f &&
            fabsf(transform.m21) < 1.0e-6f &&
            fabsf(transform.m13) < 1.0e-6f &&
            fabsf(transform.m23) < 1.0e-6f)
        {
            rectFastPath = true;
            bounds = rectBounds;
        }
    }

    /* 1) 矩形部分：复用 setClipRect 的完整语义——包围盒按当前变换映射、
       IntersectClip 与既有 clipRect/clipRegion 精确求交、NoClip 关闭、
       Picture 录制与 clipBoundingRect/clipRegion 查询状态同步。 */
    XPainter_setClipRect(self, &bounds, operation);
    if (operation == XPainterClipOperation_NoClip)
    {
        /* 对标 Qt：NoClip 关闭整个裁剪（含路径部分）。 */
        painterClipPathStateClear(&self->m_state);
        painterClipMaskCacheReset(self);
        return;
    }

    /* 2) 路径部分：存储所设路径的深拷贝（含 fillRule），供 clipPath()
       返回；非矩形快路径时按设置时的有效变换惰性光栅化覆盖掩码。
       与既有含路径裁剪做 IntersectClip 时，路径对路径的精确交集
       无法用单一路径表示，按包围盒近似（登记偏差，见头文件）。 */
    {
        XPainterPath* copy =
            (XPainterPath*)XMalloc_System(sizeof(XPainterPath));
        if (!copy) return;
        XPainterPath_init(copy);
        if (!xpainterPathCopy(copy, path))
        {
            XPainterPath_deinit(copy);
            XFree_System(copy);
            return;
        }
        painterClipPathStateClear(&self->m_state);
        self->m_state.m_clipPath = copy;
        self->m_state.m_hasClipPath = !rectFastPath;
        self->m_state.m_clipPathSerial = ++self->m_clipSerialCounter;
        if (rectFastPath)
        {
            /* 矩形路径：rect 部分已精确表达裁剪，不建掩码。 */
            painterEffectiveTransform(&self->m_state,
                                      &self->m_state.m_clipPathTransform);
        }
        else if (painterEffectiveTransform(&self->m_state,
                                           &self->m_state.m_clipPathTransform))
        {
            painterClipMaskCacheReset(self); /* 版本号已变，惰性重建。 */
        }
        else
        {
            /* 变换不可用：放弃精确掩码，保留包围盒裁剪（保守降级）。 */
            self->m_state.m_hasClipPath = false;
        }
    }
}

void XPainter_clipPath(const XPainter* self, XPainterPath* out)
{
    if (!out) return;
    XPainterPath_init(out);
    /* 对标 QPainter::clipPath()：返回所设路径（逻辑坐标，含 fillRule）
       的副本；未设置时输出空路径。 */
    if (!self || self->m_deviceKind == XPainterDevice_None ||
        !self->m_state.m_clipPath)
        return;
    (void)xpainterPathCopy(out, self->m_state.m_clipPath);
}
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */

#if XPAINTER_TEXTLAYOUT_ON
void XPainter_boundingRect(XPainter* self, const XRect* rect, int flags,
                           const char* utf8, XRect* out)
{
    int w;
    int h;
    int x = 0;
    int y = 0;
    int rw = 0;
    int rh = 0;
    const char* lp;
    int lineCount = 0;
    if (!out) return;
    XRect_init(out, 0, 0, 0, 0);
    if (!self) return;
    /* [多行口径 2026-10-07] 对标 Qt qt_format_text 的 brect：'\n' 无条件
     * 分行，宽=各行 naturalTextWidth 最大值，高=行数×行距。（WordWrap
     * 的按像素换行维度暂未在此实现——boundingRect 当前无消费者，
     * 带 WordWrap 标志时按 '\n' 分行口径返回，见函数尾注。） */
    w = 0;
    lp = utf8 ? utf8 : "";
    while (*lp != '\0')
    {
        int lw = XPainter_textWidth(&self->m_state.m_font, lp);
        if (lw > w)
            w = lw;
        ++lineCount;
        while (*lp != '\0' && *lp != '\n')
            ++lp;
        if (*lp == '\n')
            ++lp;
    }
    if (lineCount == 0)
        lineCount = 1; /* 空文本：单行空串占一行 */
    h = XPainter_textHeight(&self->m_state.m_font) * lineCount;
    if (rect)
    {
        rw = rect->width;
        rh = rect->height;
        if (flags & XPAINTER_TEXT_ALIGN_RIGHT)
            x = rect->x + rw - w;
        else if (flags & XPAINTER_TEXT_ALIGN_HCENTER)
            x = rect->x + (rw - w) / 2;
        else
            x = rect->x;
        if (flags & XPAINTER_TEXT_ALIGN_BOTTOM)
            y = rect->y + rh - h;
        else if (flags & XPAINTER_TEXT_ALIGN_VCENTER)
            y = rect->y + (rh - h) / 2;
        else
            y = rect->y;
    }
    XRect_init(out, x, y, w, h);
}

#endif /* XPAINTER_TEXTLAYOUT_ON */

#endif /* XGUI_ON */
