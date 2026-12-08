/******************************************************************************
 * @file       XPainter.h
 * @brief      XPainter 绘图器类（对标 Qt 6.8 QPainter）
 * @author     XinYueC 团队
 * @note       纯 C 的绘图器，提供两种内置绘制后端，可整体替换：
 *             - XPainter_begin_image()：把绘制命令输出到 XImage（软件光栅化）；
 *             - XPainter_begin_picture()：把绘制命令录制到 XPicture（矢量，
 *               可保存/加载/回放）。
 *             XPainter 通过基础回调（m_drawLine / m_fillRect / m_drawImage /
 *             m_save / m_restore）及可选的形状、折线、多边形和路径回调把
 *             图形操作派发给当前设备后端，因此上层
 *             也可以自定义回调实现自己的绘制引擎（如 XIcon、测试探针），
 *             无需依赖任何平台 API，可在嵌入式环境直接使用。
 ******************************************************************************/
#ifndef XPAINTER_H
#define XPAINTER_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XPicture.h"
#include "XImage.h"

/* begin_device 泛化入口参数类型（§8.0g10）：XPaintDevice 完整定义在
   XPaintDevice.h，此处前向声明避免头循环（调用方须自行 include）。 */
typedef struct XPaintDevice XPaintDevice;
#include "XGeometry.h"
#include "XPainter_config.h"
#include "XFont.h"

/* XPixmap 仅在像素图适配接口中使用，采用前向声明避免头文件依赖环。 */
typedef struct XPixmap XPixmap;
/* XScreen 前向声明（fontPixelSizeForScreen 借用指针参数；完整定义见
 * XScreen.h）。XScreen.h 反向依赖本层（其 :25 含 XImage.h），故本头不
 * 直接包含它——与 XWidget.h 同款不透明指针前向模式，避免 Window 层
 * 被拉进全部 XPainter 消费方的包含链。 */
typedef struct XScreen XScreen;
#if XPLATFORMINTEGRATION_ON && XGPU_ON
/** @brief GPU 光栅会话前向声明（完整类型由 XGpuRenderBackend.h 提供）。 */
typedef struct XGpuRenderBackend XGpuRenderBackend;
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */

/* XPicture_play() 通过 XPainter 的基础及可选高层回调派发指令；完整回调签名见下。 */

/**
 * @brief      绘制直线回调原型。
 * @param painter 绘制器对象指针。
 * @param x1 起点 X 坐标。
 * @param y1 起点 Y 坐标。
 * @param x2 终点 X 坐标。
 * @param y2 终点 Y 坐标。
 * @return 绘制成功返回 true。
 */
typedef bool (*XPainterDrawLineProc)(XPainter* painter, int x1, int y1,
                                     int x2, int y2);
/**
 * @brief      填充矩形回调原型。
 * @param painter 绘制器对象指针。
 * @param rect 待填充的矩形（不保证为空矩形）。
 * @param color ARGB32 填充颜色。
 * @return 绘制成功返回 true。
 */
typedef bool (*XPainterFillRectProc)(XPainter* painter, const XRect* rect,
                                     uint32_t color);
/**
 * @brief      绘制图像回调原型。
 * @param painter 绘制器对象指针。
 * @param image 待绘制的源图像（保证非空）。
 * @param x 目标左上角 X 坐标。
 * @param y 目标左上角 Y 坐标。
 * @return 绘制成功返回 true。
 */
typedef bool (*XPainterDrawImageProc)(XPainter* painter, const XImage* image,
                                      int x, int y);
/**
 * @brief      保存绘制状态回调原型。
 * @param painter 绘制器对象指针。
 * @return 保存成功返回 true。
 */
typedef bool (*XPainterSaveProc)(XPainter* painter);
/**
 * @brief      恢复绘制状态回调原型。
 * @param painter 绘制器对象指针。
 * @return 恢复成功返回 true。
 */
typedef bool (*XPainterRestoreProc)(XPainter* painter);

#if XPAINTER_SHAPE_ON
/**
 * @brief      形状命令枚举（对标 QPainter 形状 API 的子集）。
 */
typedef enum XPainterShapeOp
{
    XPainterShapeOp_Ellipse = 1,      /**< 椭圆（drawEllipse）。 */
    XPainterShapeOp_Arc = 2,          /**< 圆弧（drawArc）。 */
    XPainterShapeOp_Pie = 3,          /**< 扇形（drawPie）。 */
    XPainterShapeOp_Chord = 4,        /**< 弦形（drawChord）。 */
    XPainterShapeOp_RoundedRect = 5   /**< 圆角矩形（drawRoundedRect）。 */
} XPainterShapeOp;

/**
 * @brief      形状绘制回调原型。
 * @param painter 绘制器对象指针。
 * @param op 形状命令枚举。
 * @param rect 外接矩形。
 * @param startAngle 起始角，1/16 度；无角度形状传 0。
 * @param spanAngle 跨越角，1/16 度；无角度形状传 0。
 * @param filled 是否填充内部；无填充概念时传 false。
 * @param xRadius X 方向圆角半径；非圆角形状传 0。
 * @param yRadius Y 方向圆角半径；非圆角形状传 0。
 * @return 绘制成功返回 true。
 */
typedef bool (*XPainterDrawShapeProc)(XPainter* painter, XPainterShapeOp op,
                                     const XRect* rect, int startAngle,
                                     int spanAngle, bool filled,
                                     int xRadius, int yRadius);
#endif /* XPAINTER_SHAPE_ON */

/**
 * @brief 多边形填充规则（对标 Qt::FillRule）。
 * @note OddEven 按射线交点奇偶性填充；Winding 按边方向绕组数非零填充。
 */
typedef enum XPainterFillRule
{
    XPainterFillRule_OddEven = 0, /**< 奇偶填充（Qt::OddEvenFill）。 */
    XPainterFillRule_Winding = 1  /**< 非零绕组填充（Qt::WindingFill）。 */
} XPainterFillRule;

#if XPAINTER_POLYGON_ON

/**
 * @brief      折线绘制回调原型。
 * @param painter 绘制器对象指针。
 * @param points 顶点数组；回调应只读该数组，数组由调用方保持有效至函数返回。
 * @param count 顶点数量。
 * @return 绘制成功返回 true。
 */
typedef bool (*XPainterDrawPolylineProc)(XPainter* painter,
                                         const XPoint* points, int count);

/**
 * @brief      多边形绘制回调原型。
 * @param painter 绘制器对象指针。
 * @param points 顶点数组；回调应只读该数组，数组由调用方保持有效至函数返回。
 * @param count 顶点数量。
 * @param filled 是否要求使用当前画刷填充内部。
 * @param fillRule 填充规则（对标 Qt::FillRule）。
 * @return 绘制成功返回 true。
 */
typedef bool (*XPainterDrawPolygonProc)(XPainter* painter,
                                        const XPoint* points, int count,
                                        bool filled,
                                        XPainterFillRule fillRule);

/**
 * @brief      点集绘制回调原型。
 * @param painter 绘制器对象指针。
 * @param points 点数组；回调应只读该数组，数组由调用方保持有效至函数返回。
 * @param count 点数量。
 * @return 全部绘制成功返回 true。
 */
typedef bool (*XPainterDrawPointsProc)(XPainter* painter,
                                       const XPoint* points, int count);
#endif /* XPAINTER_POLYGON_ON */

#if XPAINTER_PATH_ON
/**
 * @brief      XPainterPath 前向声明（完整定义见文件后部）。
 */
typedef struct XPainterPath XPainterPath;

/**
 * @brief      路径绘制命令枚举（对标 QPainter::drawPath/fillPath/strokePath）。
 */
typedef enum XPainterPathOp
{
    XPainterPathOp_Draw = 1,   /**< 填充并描边路径（drawPath）。 */
    XPainterPathOp_Fill = 2,   /**< 仅填充路径内部（fillPath）。 */
    XPainterPathOp_Stroke = 3  /**< 仅描边路径轮廓（strokePath）。 */
} XPainterPathOp;

/**
 * @brief      路径绘制高层回调原型。
 * @param painter 绘制器对象指针。
 * @param op 路径绘制命令枚举。
 * @param path 路径对象；回调应只读该对象，对象由调用方保持有效至函数返回。
 * @return 绘制成功返回 true。
 * @note       回调非空时优先于内置路径展平实现；NULL/空路径不会派发本回调。
 */
typedef bool (*XPainterDrawPathProc)(XPainter* painter, XPainterPathOp op,
                                     const XPainterPath* path);
#endif /* XPAINTER_PATH_ON */

/**
 * @brief      合成模式枚举（对标 Qt 6.8 QPainter::CompositionMode）。
 * @note       全部 38 个值与 Qt 完全同序；软件 XImage 后端实现
 *             前 24 个 Porter-Duff 与 SVG 1.2 混合模式，以及对完整
 *             ARGB32 像素执行逐位运算的 14 个 RasterOp 模式。
 */
typedef enum XPainterCompositionMode
{
    XPainterCompositionMode_SourceOver = 0,       /**< 源覆盖模式。 */
    XPainterCompositionMode_DestinationOver = 1,  /**< 目标覆盖源。 */
    XPainterCompositionMode_Clear = 2,            /**< 清除源和目标交集。 */
    XPainterCompositionMode_Source = 3,            /**< 源替换目标。 */
    XPainterCompositionMode_Destination = 4,       /**< 保留目标。 */
    XPainterCompositionMode_SourceIn = 5,          /**< 源保留在目标不透明区域。 */
    XPainterCompositionMode_DestinationIn = 6,     /**< 目标保留在源不透明区域。 */
    XPainterCompositionMode_SourceOut = 7,         /**< 源位于目标外部。 */
    XPainterCompositionMode_DestinationOut = 8,    /**< 目标位于源外部。 */
    XPainterCompositionMode_SourceAtop = 9,        /**< 源覆盖在目标上且受目标覆盖范围限制。 */
    XPainterCompositionMode_DestinationAtop = 10, /**< 目标覆盖在源上且受源覆盖范围限制。 */
    XPainterCompositionMode_Xor = 11,              /**< 源与目标的互斥区域。 */
    XPainterCompositionMode_Plus = 12,             /**< 源目标颜色与 Alpha 相加并钳位。 */
    XPainterCompositionMode_Multiply = 13,         /**< 乘法混合。 */
    XPainterCompositionMode_Screen = 14,           /**< 滤色混合。 */
    XPainterCompositionMode_Overlay = 15,          /**< 叠加混合。 */
    XPainterCompositionMode_Darken = 16,           /**< 取较暗颜色。 */
    XPainterCompositionMode_Lighten = 17,           /**< 取较亮颜色。 */
    XPainterCompositionMode_ColorDodge = 18,       /**< 颜色减淡。 */
    XPainterCompositionMode_ColorBurn = 19,        /**< 颜色加深。 */
    XPainterCompositionMode_HardLight = 20,        /**< 强光。 */
    XPainterCompositionMode_SoftLight = 21,        /**< 柔光。 */
    XPainterCompositionMode_Difference = 22,       /**< 差值。 */
    XPainterCompositionMode_Exclusion = 23,        /**< 排除。 */
    XPainterCompositionMode_RasterOp_SourceOrDestination = 24,
                                                     /**< ROP：源或目标。 */
    XPainterCompositionMode_RasterOp_SourceAndDestination = 25,
                                                     /**< ROP：源与目标。 */
    XPainterCompositionMode_RasterOp_SourceXorDestination = 26,
                                                     /**< ROP：源异或目标。 */
    XPainterCompositionMode_RasterOp_NotSourceAndNotDestination = 27,
                                                     /**< ROP：非源且非目标。 */
    XPainterCompositionMode_RasterOp_NotSourceOrNotDestination = 28,
                                                     /**< ROP：非源或非目标。 */
    XPainterCompositionMode_RasterOp_NotSourceXorDestination = 29,
                                                     /**< ROP：非源异或非目标。 */
    XPainterCompositionMode_RasterOp_NotSource = 30, /**< ROP：非源。 */
    XPainterCompositionMode_RasterOp_NotSourceAndDestination = 31,
                                                     /**< ROP：非源且目标。 */
    XPainterCompositionMode_RasterOp_SourceAndNotDestination = 32,
                                                     /**< ROP：源且非目标。 */
    XPainterCompositionMode_RasterOp_NotSourceOrDestination = 33,
                                                     /**< ROP：非源或目标。 */
    XPainterCompositionMode_RasterOp_SourceOrNotDestination = 34,
                                                     /**< ROP：源或非目标。 */
    XPainterCompositionMode_RasterOp_ClearDestination = 35,
                                                     /**< ROP：清除目标。 */
    XPainterCompositionMode_RasterOp_SetDestination = 36,
                                                     /**< ROP：设置目标。 */
    XPainterCompositionMode_RasterOp_NotDestination = 37
                                                     /**< ROP：非目标。 */
} XPainterCompositionMode;

#if XPAINTER_BACKGROUND_ON
/**
 * @brief 背景填充模式（对标 Qt 6.8 Qt::BGMode）。
 * @note TransparentMode 为 QPainter 默认值；OpaqueMode 只在需要绘制
 *       不透明文本或点阵图案时使用当前 background 画刷。
 */
typedef enum XPainterBackgroundMode
{
    XPainterBackgroundMode_Transparent = 0, /**< 透明背景（默认）。 */
    XPainterBackgroundMode_Opaque = 1       /**< 使用背景颜色填充。 */
} XPainterBackgroundMode;
#endif /* XPAINTER_BACKGROUND_ON */

#if XPAINTER_CLIP_ON
/**
 * @brief 裁剪操作枚举（对标 Qt::ClipOperation，数值与 Qt 6.8 一致）。
 */
typedef enum XPainterClipOperation
{
    XPainterClipOperation_NoClip = 0,       /**< 关闭当前裁剪。 */
    XPainterClipOperation_ReplaceClip = 1,  /**< 用新矩形替换当前裁剪。 */
    XPainterClipOperation_IntersectClip = 2 /**< 新矩形与当前裁剪取交集。 */
} XPainterClipOperation;
#endif /* XPAINTER_CLIP_ON */

#if XPAINTER_RENDERHINT_ON
/** @brief 渲染提示位（对标 QPainter::RenderHint，数值与 Qt 6.8 一致）。 */
typedef enum XPainterRenderHint
{
    XPainterRenderHint_Antialiasing = 0x01,             /**< 抗锯齿：图元边缘平滑（位 0；可按位组合）。 */
    XPainterRenderHint_TextAntialiasing = 0x02,         /**< 文本抗锯齿（位 1；可按位组合）。 */
    XPainterRenderHint_SmoothPixmapTransform = 0x04,    /**< 图像变换使用平滑插值（位 2；可按位组合）。 */
    XPainterRenderHint_VerticalSubpixelPositioning = 0x08, /**< 文本垂直方向亚像素定位（位 3；可按位组合）。 */
    XPainterRenderHint_LosslessImageRendering = 0x40,   /**< 图像绘制不做有损优化（位 6；可按位组合）。 */
    XPainterRenderHint_NonCosmeticBrushPatterns = 0x80  /**< 图案画刷随世界变换缩放/旋转（位 7；可按位组合）。 */
} XPainterRenderHint;
typedef uint32_t XPainterRenderHints;
#endif /* XPAINTER_RENDERHINT_ON */

/* ========== 画笔/画刷/渐变色/文本布局类型（对标 QPen/QBrush/QGradient/TextFlag） ========== */

#if XPAINTER_PENSTYLE_ON
/** @brief 画笔线段样式（对标 Qt 6.8 QPen::Style）。 */
typedef enum XPainterPenStyle
{
    XPainterPenStyle_NoPen = 0,      /**< 不绘制线段 */
    XPainterPenStyle_SolidLine = 1,  /**< 实线 */
    XPainterPenStyle_DashLine = 2,   /**< 虚线 */
    XPainterPenStyle_DotLine = 3,    /**< 点线 */
    XPainterPenStyle_DashDotLine = 4,    /**< 一点一划 */
    XPainterPenStyle_DashDotDotLine = 5, /**< 两点一划 */
    XPainterPenStyle_CustomDashLine = 6 /**< 自定义虚线（空节距按实线处理，对标 Qt setDashPattern 忽略空列表） */
} XPainterPenStyle;

/** @brief 画笔端点样式（对标 Qt 6.8 QPen::CapStyle）。 */
typedef enum XPainterPenCapStyle
{
    XPainterPenCapStyle_FlatCap = 0x00,   /**< 平头端点 */
    XPainterPenCapStyle_SquareCap = 0x10, /**< 方头端点（含半线宽外延） */
    XPainterPenCapStyle_RoundCap = 0x20   /**< 圆头端点（同样可用作圆点） */
} XPainterPenCapStyle;

/** @brief 画笔拐角样式（对标 Qt 6.8 QPen::JoinStyle）。 */
typedef enum XPainterPenJoinStyle
{
    XPainterPenJoinStyle_MiterJoin = 0x00, /**< 斜接拐角 */
    XPainterPenJoinStyle_BevelJoin = 0x40, /**< 平切拐角（默认） */
    XPainterPenJoinStyle_RoundJoin = 0x80  /**< 圆角拐角 */
} XPainterPenJoinStyle;
#endif /* XPAINTER_PENSTYLE_ON */

#if XPAINTER_BRUSH_ON
/** @brief 画刷样式（对标 Qt 6.8 QBrush::Style）。 */
typedef enum XPainterBrushStyle
{
    XPainterBrushStyle_NoBrush = 0,              /**< 不填充 */
    XPainterBrushStyle_SolidPattern = 1,         /**< 纯色填充 */
    XPainterBrushStyle_Dense1Pattern = 2,         /**< 12.5% 密度图案 */
    XPainterBrushStyle_Dense2Pattern = 3,         /**< 25% 密度图案 */
    XPainterBrushStyle_Dense3Pattern = 4,         /**< 37.5% 密度图案 */
    XPainterBrushStyle_Dense4Pattern = 5,         /**< 50% 密度图案 */
    XPainterBrushStyle_Dense5Pattern = 6,         /**< 62.5% 密度图案 */
    XPainterBrushStyle_Dense6Pattern = 7,         /**< 75% 密度图案 */
    XPainterBrushStyle_Dense7Pattern = 8,         /**< 87.5% 密度图案 */
    XPainterBrushStyle_HorPattern = 9,            /**< 水平线图案 */
    XPainterBrushStyle_VerPattern = 10,           /**< 垂直线图案 */
    XPainterBrushStyle_CrossPattern = 11,         /**< 十字线图案 */
    XPainterBrushStyle_BDiagPattern = 12,         /**< 反斜线图案 */
    XPainterBrushStyle_FDiagPattern = 13,         /**< 正斜线图案 */
    XPainterBrushStyle_DiagCrossPattern = 14,     /**< 交叉斜线图案 */
    XPainterBrushStyle_LinearGradientPattern = 15,/**< 线性渐变色 */
    XPainterBrushStyle_RadialGradientPattern = 16,/**< 径向渐变色 */
    XPainterBrushStyle_ConicalGradientPattern = 17,/**< 锥形渐变色 */
    XPainterBrushStyle_TexturePattern = 24        /**< 纹理图案（需图像资源，当前不支持） */
} XPainterBrushStyle;

/** @brief 渐变色类型（对标 Qt 6.8 QGradient::Type）。 */
typedef enum XPainterGradientType
{
    XPainterGradientType_Linear = 0,  /**< 线性渐变：起点与终点间颜色插值。 */
    XPainterGradientType_Radial = 1,  /**< 径向渐变：圆心经焦点向外辐射插值。 */
    XPainterGradientType_Conical = 2  /**< 锥形渐变：绕中心按角度扫掠插值。 */
} XPainterGradientType;

/** @brief 渐变色停止点（对标 QGradientStop）。 */
typedef struct XPainterGradientStop
{
    float m_position;   /**< 0.0~1.0 位置。 */
    uint32_t m_color;   /**< ARGB32 颜色。 */
} XPainterGradientStop;

/** @brief 单段渐变色中最多停止点数量（固定数组，嵌入式友好，无需堆分配）。 */
#define XPAINTER_GRADIENT_MAX_STOPS 8

/** @brief 渐变色描述（对标 QGradient 的最小子集）。
 * @note 线性渐变：m_start=(startX,startY)、m_end=(endX,endY)；
 *       径向渐变：m_center 为圆心、m_focal 为焦点、m_radius/hr 为半径；
 *       锥形渐变：m_center 为锥心，m_angleDeg 为起始角。 */
typedef struct XPainterGradient
{
    XPainterGradientType m_type;                  /**< 渐变类型。 */
    float m_startX, m_startY;                     /**< 线性渐变起点。 */
    float m_endX, m_endY;                         /**< 线性渐变终点。 */
    float m_centerX, m_centerY;                   /**< 径向/锥形中心。 */
    float m_focalX, m_focalY;                     /**< 径向焦点。 */
    float m_radius;                               /**< 径向半径。 */
    float m_angleDeg;                             /**< 锥形起始角（度，顺时针）。 */
    int m_stopCount;                              /**< 停止点数量。 */
    XPainterGradientStop m_stops[XPAINTER_GRADIENT_MAX_STOPS]; /**< 停止点表。 */
} XPainterGradient;

/** @brief 画刷描述（对标 QBrush 的最小子集）。 */
typedef struct XPainterBrush
{
    XPainterBrushStyle m_style;   /**< 画刷样式。 */
    uint32_t m_color;             /**< 纯色画刷颜色（ARGB32）。 */
    XPainterGradient m_gradient;  /**< 渐变色画刷描述（仅渐变样式有意义）。 */
} XPainterBrush;
#endif /* XPAINTER_BRUSH_ON */

#if XPAINTER_TEXTLAYOUT_ON
/** @brief 文本布局标志（对标 Qt 6.8 Qt::AlignmentFlag / Qt::TextFlag 全集合，
 *  数值与 Qt 保持一致）。 */
typedef uint32_t XPainterTextFlags;
enum
{
    XPAINTER_TEXT_ALIGN_LEFT    = 0x0001u,  /**< 水平左对齐（AlignLeft）。 */
    XPAINTER_TEXT_ALIGN_LEADING = XPAINTER_TEXT_ALIGN_LEFT, /**< 前导对齐别名（AlignLeading）。 */
    XPAINTER_TEXT_ALIGN_RIGHT   = 0x0002u,  /**< 水平右对齐（AlignRight）。 */
    XPAINTER_TEXT_ALIGN_TRAILING = XPAINTER_TEXT_ALIGN_RIGHT, /**< 尾随对齐别名（AlignTrailing）。 */
    XPAINTER_TEXT_ALIGN_HCENTER = 0x0004u,  /**< 水平居中（AlignHCenter）。 */
    XPAINTER_TEXT_ALIGN_JUSTIFY = 0x0008u,  /**< 两端对齐（AlignJustify）。 */
    XPAINTER_TEXT_ALIGN_ABSOLUTE = 0x0010u, /**< 左右对齐不随布局方向翻转（AlignAbsolute）。 */
    XPAINTER_TEXT_ALIGN_HORIZONTAL_MASK = XPAINTER_TEXT_ALIGN_LEFT |
                                          XPAINTER_TEXT_ALIGN_RIGHT |
                                          XPAINTER_TEXT_ALIGN_HCENTER |
                                          XPAINTER_TEXT_ALIGN_JUSTIFY |
                                          XPAINTER_TEXT_ALIGN_ABSOLUTE, /**< 水平对齐掩码。 */
    XPAINTER_TEXT_ALIGN_TOP     = 0x0020u,  /**< 垂直顶对齐（AlignTop）。 */
    XPAINTER_TEXT_ALIGN_BOTTOM  = 0x0040u,  /**< 垂直底对齐（AlignBottom）。 */
    XPAINTER_TEXT_ALIGN_VCENTER = 0x0080u,  /**< 垂直居中（AlignVCenter）。 */
    XPAINTER_TEXT_ALIGN_BASELINE = 0x0100u, /**< 基线对齐（AlignBaseline）；与 TextSingleLine 同值。 */
    XPAINTER_TEXT_ALIGN_VERTICAL_MASK = XPAINTER_TEXT_ALIGN_TOP |
                                        XPAINTER_TEXT_ALIGN_BOTTOM |
                                        XPAINTER_TEXT_ALIGN_VCENTER |
                                        XPAINTER_TEXT_ALIGN_BASELINE, /**< 垂直对齐掩码。 */
    XPAINTER_TEXT_ALIGN_CENTER = XPAINTER_TEXT_ALIGN_HCENTER | XPAINTER_TEXT_ALIGN_VCENTER, /**< 居中对齐（AlignCenter）。 */
    XPAINTER_TEXT_SINGLE_LINE        = 0x0100u, /**< 单行模式（TextSingleLine）。 */
    XPAINTER_TEXT_DONT_CLIP          = 0x0200u, /**< 不裁剪到矩形（TextDontClip）。 */
    XPAINTER_TEXT_EXPAND_TABS        = 0x0400u, /**< 制表符展开（TextExpandTabs）。 */
    XPAINTER_TEXT_SHOW_MNEMONIC      = 0x0800u, /**< 显示助记键下划线（TextShowMnemonic）。 */
    XPAINTER_TEXT_WORD_WRAP          = 0x1000u, /**< 按词换行（TextWordWrap）。 */
    XPAINTER_TEXT_WRAP_ANYWHERE      = 0x2000u, /**< 任意处换行（TextWrapAnywhere）。 */
    XPAINTER_TEXT_DONT_PRINT         = 0x4000u, /**< 不打印文本（TextDontPrint）。 */
    XPAINTER_TEXT_HIDE_MNEMONIC      = 0x8000u, /**< 隐藏助记键（TextHideMnemonic）。 */
    XPAINTER_TEXT_JUSTIFICATION_FORCED = 0x10000u, /**< 强制两端对齐（仅标记，不产生拉伸）。 */
    XPAINTER_TEXT_FORCE_LEFT_TO_RIGHT = 0x20000u, /**< 强制从左到右（TextForceLeftToRight）。 */
    XPAINTER_TEXT_FORCE_RIGHT_TO_LEFT = 0x40000u, /**< 强制从右到左（TextForceRightToLeft）。 */
    XPAINTER_TEXT_LONGEST_VARIANT    = 0x80000u, /**< 多变体取最长（当前无多变体）。 */
    XPAINTER_TEXT_INCLUDE_TRAILING_SPACES = 0x08000000u /**< 包含行尾空格（TextIncludeTrailingSpaces）。 */
};
#endif /* XPAINTER_TEXTLAYOUT_ON */

/**
 * @brief      当前绑定的绘制设备类型枚举。
 * @note       内部成员 m_deviceKind 使用，上层仅可通过
 *             XPainter_isActive()/XPainter_device() 查询。
 */
typedef enum XPainterDeviceKind
{
    XPainterDevice_None = 0,   /**< 未绑定设备 */
    XPainterDevice_Image = 1,  /**< 已绑定 XImage（软件光栅化） */
    XPainterDevice_Picture = 2 /**< 已绑定 XPicture（指令录制） */
} XPainterDeviceKind;

/**
 * @brief XPainter 图像设备的实际光栅后端。
 * @details Raster 始终可用且为默认；Gpu 仅在 XGPU_ON=1、运行时请求且
 *          OpenGL 会话创建成功时返回。GPU 中途遇到未实现原语后会变回
 *          Raster，以软件完成本帧剩余命令。
 */
typedef enum XPainterRasterBackend
{
    XPainterRasterBackend_Raster = 0, /**< 软件光栅化后端；始终可用且为默认。 */
    XPainterRasterBackend_Gpu = 1     /**< GPU 后端；仅在 XGPU_ON 开启、运行时请求且会话创建成功时使用，遇未实现原语回落 Raster。 */
} XPainterRasterBackend;

#if XPAINTER_LAYOUT_DIRECTION_ON
/** @brief 文本布局方向（对标 Qt::LayoutDirection）。 */
typedef enum XPainterLayoutDirection
{
    XPainterLayoutDirection_LeftToRight = 0, /**< 从左到右。 */
    XPainterLayoutDirection_RightToLeft = 1, /**< 从右到左。 */
    XPainterLayoutDirection_Auto = 2        /**< 根据文本内容自动判断。 */
} XPainterLayoutDirection;
#endif /* XPAINTER_LAYOUT_DIRECTION_ON */

/**
 * @brief      XPainter 当前绘制状态快照。
 * @note       save()/restore() 保存与恢复的正是该结构体内容；
 *             上层可直接通过 XPainter 对象的 m_state 成员只读查询。
 */
typedef struct XPainterState
{
#if XPAINTER_PENSTYLE_ON
    XPainterPenStyle m_penStyle;          /**< 画笔线段样式（对标 QPen::style）。 */
    XPainterPenCapStyle m_penCap;         /**< 画笔端点样式（默认 SquareCap）。 */
    XPainterPenJoinStyle m_penJoin;       /**< 画笔拐角样式（默认 BevelJoin）。 */
    float m_miterLimit;                   /**< MiterJoin 斜接上限（对标 QPen::miterLimit；
                                               miter 长度与笔宽之比阈值，默认 2，下限 1；
                                               save()/restore() 随本结构体整体快照）。 */
    float m_dashPattern[16];              /**< 用户虚线节距（对标 QPen::dashPattern；单位为笔宽倍数）。 */
    int m_dashCount;                      /**< 用户虚线节距数（0=未设置）。 */
#endif
    uint32_t m_penColor;        /**< 画笔颜色（ARGB32）。 */
    int m_penWidth;             /**< 画笔宽度（像素；0 表示 cosmetic）。 */
    uint32_t m_brushColor;      /**< 画刷颜色（ARGB32）。 */
#if XPAINTER_BRUSH_ON
    XPainterBrush m_brush;      /**< 完整画刷描述（对标 QBrush，含样式与渐变色）。 */
#endif
#if XPAINTER_BRUSH_ORIGIN_ON
    float m_brushOriginX;       /**< 画刷原点 X（对标 QPainter::brushOrigin）。 */
    float m_brushOriginY;       /**< 画刷原点 Y（对标 QPainter::brushOrigin）。 */
#endif
    uint32_t m_backgroundColor; /**< 背景颜色（ARGB32，默认不透明白；对标 QPainter::setBackground）。 */
#if XPAINTER_BACKGROUND_ON
    XPainterBackgroundMode m_backgroundMode; /**< 背景填充模式（默认 Transparent）。 */
#if XPAINTER_BRUSH_ON
    XPainterBrush m_backgroundBrush; /**< 背景画刷（对标 QPainter::background）。 */
#endif /* XPAINTER_BRUSH_ON */
#endif /* XPAINTER_BACKGROUND_ON */
#if XPAINTER_CLIP_ON
    bool m_hasClip;             /**< 是否启用裁剪（false 表示不裁剪）。 */
    bool m_hasClipRect;         /**< 是否保存过可重新启用的裁剪记录。 */
    XRect m_clipRect;           /**< 当前组合裁剪的设备坐标包围矩形。 */
    XPainterClipOperation m_clipOperation; /**< 最近一次裁剪操作。 */
#if XPAINTER_CLIP_REGION_ON
    XRegion m_clipRegion;       /**< 当前组合裁剪的设备坐标区域。 */
#endif /* XPAINTER_CLIP_REGION_ON */
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
    XPainterPath* m_clipPath;   /**< 当前裁剪路径（逻辑坐标深拷贝，含 fillRule；
                                     NULL 表示未设置。对标 Qt QPainterState 中
                                     保存的 clipPath，clipPath() 返回其副本）。 */
    bool m_hasClipPath;         /**< 是否启用精确路径光栅裁剪；矩形路径按 Qt
                                     raster 引擎的矩形快路径语义退化为 clipRect，
                                     此时为 false（掩码零开销）。 */
    int m_clipPathSerial;       /**< 路径裁剪版本号（painter 侧覆盖掩码缓存的
                                     失效配对键；0 表示从未设置）。 */
    XImageTransform m_clipPathTransform; /**< 设置路径时的有效变换快照：Qt 的
                                     裁剪路径在设置时即映射到设备空间，此后
                                     变换不再回溯影响裁剪（QPainter 同语义），
                                     掩码按该快照延迟重建。 */
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
#endif /* XPAINTER_CLIP_ON */
    XImageTransform m_transform; /**< 用户坐标到设备坐标的变换矩阵。 */
#if XPAINTER_WORLD_MATRIX_ON
    bool m_worldMatrixEnabled;  /**< 是否把 m_transform 应用于绘制（对标 QPainter::worldMatrixEnabled）。 */
#endif /* XPAINTER_WORLD_MATRIX_ON */
#if XPAINTER_VIEW_TRANSFORM_ON
    XRect m_window;             /**< 逻辑窗口矩形（对标 QPainter::window）。 */
    XRect m_viewport;           /**< 设备视口矩形（对标 QPainter::viewport）。 */
    bool m_viewTransformEnabled;/**< 是否把 window/viewport 映射应用于绘制。 */
#endif /* XPAINTER_VIEW_TRANSFORM_ON */
    float m_opacity;            /**< 整体不透明度（0.0~1.0）。 */
    XPainterCompositionMode m_compositionMode; /**< 合成模式。 */
#if XPAINTER_RENDERHINT_ON
    XPainterRenderHints m_renderHints; /**< 渲染提示位集合。 */
#endif /* XPAINTER_RENDERHINT_ON */
#if XPAINTER_LAYOUT_DIRECTION_ON
    XPainterLayoutDirection m_layoutDirection; /**< 文本布局方向。 */
#endif /* XPAINTER_LAYOUT_DIRECTION_ON */
    XFont m_font;               /**< 当前字体（对标 QPainter::font）。 */
    /* 【本结构体新增字段一律尾部追加，禁止中段插位（2026-11-11 段错误根修）】
     * XPainterState 的布局被两类「跨编译单元静态偏移」消费：save()/restore()
     * 对本结构体整块快照（含 m_font 的 XString* 指针），以及 XPicture.c 等
     * 其它 TU 按 `painter->m_state.m_font` 静态偏移直读。中段插位 + 增量
     * 编译的旧 .obj 混编时，写侧（旧 XPainter.c.obj）与读侧（新 XPicture.c.obj）
     * 对 m_font 的偏移错开 8 字节：init 把 pointSizeF=12.0 写进新读侧的
     * m_styleName 指针槽，XPicture_play 回放 SetFont 即把它当 XFont* 传入
     * XClass_delete_base（rax=0x4028000000000000）段错误。字段一律尾部
     * 追加 ⇒ 指针字段偏移在混编期保持不变，最坏退化为「新字段读到旧值」，
     * 不会把值字段位模式当指针解引用。 */
    float m_devicePixelRatio;   /**< 绘制设备的 DPR 基础变换系数（Qt
                                     QPainterPrivate::hidpiScaleTransform，
                                     qpainter.cpp:227-231）。由
                                     XPainter_begin_image 从目标图像元数据
                                     （XImage_devicePixelRatio，QBackingStore
                                     为绘制设备挂 dpr 的 Qt 口径）读定，
                                     painterEffectiveTransform 末端折入——
                                     save/restore/setTransform 不可擦除，
                                     对用户查询等效「设备变换」。1.0=无
                                     DPR 层（旧链逐位等值）。 */
} XPainterState;

/**
 * @brief      XPainter 绘图器类结构体（对标 Qt 6.8 QPainter）。
 * @note       值样式上下文结构体，不持有图像/图片所有权，调用方负责
 *             管理被绘制对象生命周期。结构体内存有内部状态栈指针，
 *             请勿用 memcpy/赋值拷贝；需要复用请重新 init。
 *             - m_state：当前绘制状态，可通过公开 setter 修改；
 *             - m_stateStack：save()/restore() 使用的状态栈，勿直接操作；
 *             - 回调字段在 XPainter_begin_image()/begin_picture()、
 *               XPainter_end() 时由 XPainter 自动维护，也可手工替换
 *               （如测试探针、其他绘制引擎）。
 */
typedef struct XPainter
{
    void* m_userData;                 /**< 用户数据指针，不转移所有权。 */

    /* ========== 绘制引擎回调（两种内置后端 + 自定义引擎共用） ========== */
    XPainterDrawLineProc m_drawLine;  /**< 画线回调。 */
    XPainterFillRectProc m_fillRect;  /**< 填充矩形回调。 */
    XPainterDrawImageProc m_drawImage;/**< 绘制图像回调。 */
    XPainterSaveProc m_save;          /**< 保存状态回调。 */
    XPainterRestoreProc m_restore;    /**< 恢复状态回调。 */
#if XPAINTER_SHAPE_ON
    XPainterDrawShapeProc m_drawShape;/**< 形状命令高层回调；为空时按基础指令分解。 */
#endif
#if XPAINTER_POLYGON_ON
    XPainterDrawPolylineProc m_drawPolyline;/**< 折线高层回调；为空时按画线逐段分解。 */
    XPainterDrawPolygonProc m_drawPolygon;  /**< 多边形高层回调；为空时按扫描线本地实现。 */
    XPainterDrawPointsProc m_drawPoints;    /**< 点集高层回调；为空时逐点绘制。 */
#endif
#if XPAINTER_PATH_ON
    XPainterDrawPathProc m_drawPath;        /**< 路径绘制高层回调；为空时按路径展平分解。 */
#endif
    /* ========== 当前绑定设备 ========== */
    XPainterDeviceKind m_deviceKind;  /**< 已绑定的设备类型。 */
    XImage* m_image;                  /**< 软件光栅化目标图像（仅 Image 后端）。 */
    XPicture* m_picture;              /**< 指令录制目标图片（仅 Picture 后端）。 */
#if XPLATFORMINTEGRATION_ON && XGPU_ON
    XGpuRenderBackend* m_gpuBackend;  /**< GPU 光栅会话（仅 Image+GPU 后端；拥有会话引用，end 归还）。 */
    bool m_gpuActive;                 /**< 当前帧是否走 GPU 快速路径（false=软件）。 */
#endif /* XPLATFORMINTEGRATION_ON && XGPU_ON */

    /* ========== 绘制状态 ========== */
    XPainterState m_state;            /**< 当前绘制状态。 */

    /* ========== save/restore 状态栈（内部维护，勿直接访问） ========== */
    XPainterState* m_stateStack;      /**< 状态栈动态数组。 */
    int m_stateCount;                 /**< 栈内状态数量。 */
    int m_stateCapacity;              /**< 栈容量。 */
    bool m_initialized;               /**< 是否已完成 init 且尚未 deinit。 */
    bool m_replaying;                 /**< 是否正在回放 Picture，禁止重复记录状态命令。 */
#if XPAINTER_CLIP_ON && XPAINTER_PATH_ON
    /* 裁剪路径覆盖掩码缓存（内部维护，勿直接访问）：按设备空间把当前
       m_state.m_clipPath 光栅化为每像素 8 位覆盖，键为
       m_state.m_clipPathSerial + 目标图像指针，任何一者变化即重建。 */
    uint8_t* m_clipMaskData;          /**< 覆盖掩码缓冲（width*height 字节；可 NULL）。 */
    XImage* m_clipMaskImage;          /**< 构建掩码时的目标图像（换目标即重建）。 */
    int m_clipMaskWidth;              /**< 掩码宽度（0 表示空掩码=全部拒绝）。 */
    int m_clipMaskHeight;             /**< 掩码高度。 */
    int m_clipMaskLeft;               /**< 掩码左上角的设备 X。 */
    int m_clipMaskTop;                /**< 掩码左上角的设备 Y。 */
    int m_clipMaskSerial;             /**< 构建掩码时的路径版本号。 */
    int m_clipSerialCounter;          /**< 路径版本号单调计数器（setClipPath 递增）。 */
#endif /* XPAINTER_CLIP_ON && XPAINTER_PATH_ON */
} XPainter;

/* ========== 生命周期 ========== */

/**
 * @brief      初始化 XPainter（不绑定设备，设置默认绘制状态）。
 * @param self 待初始化的绘制器指针。
 * @param userData 用户数据指针，可通过 m_userData 访问，不转移所有权。
 */
void XPainter_init(XPainter* self, void* userData);

/**
 * @brief      释放 XPainter 内部资源（状态栈并解除设备绑定）。
 * @param self 待释放的绘制器指针；NULL 时直接返回。
 */
void XPainter_deinit(XPainter* self);

/* ========== 设备绑定 ========== */

/**
 * @brief      绑定软件光栅化后端，后续绘制输出到指定图像。
 * @param self 绘制器指针。
 * @param image 目标图像；可为任意像素格式，空图像返回 false。
 * @return 绑定成功返回 true。
 * @note       已有活动绑定时返回 false，原绑定与状态保持不变；需先调用
 *             XPainter_end() 再绑定新图像。图像所有权仍归调用方。
 */
bool XPainter_begin_image(XPainter* self, XImage* image);

/** @brief 返回当前图像绘制使用的实际后端；非活动绘制器返回 Raster。 */
XPainterRasterBackend XPainter_rasterBackend(const XPainter* self);

/**
 * @brief      绑定指令录制后端，后续绘制作为指令录制到指定图片。
 * @param self 绘制器指针。
 * @param picture 目标图片；录制命令会追加入其现有指令流。
 * @return 绑定成功返回 true。
 * @note       已有活动绑定时返回 false，原绑定与状态保持不变；需先调用
 *             XPainter_end() 再绑定新图片。图片所有权仍归调用方。
 */
bool XPainter_begin_picture(XPainter* self, XPicture* picture);

/**
 * @brief      泛化设备绑定（§8.0g10：对标 QPainter::begin(QPaintDevice*)，
 *             Qt 6.8 qpainter.h:59）。
 * @details    经设备的 beginPainter 回调把绘制装配权交还设备：设备侧
 *             回调内部调用 begin_image/begin_picture（或未来其它后端）
 *             完成回调表装配，本入口不复制装配逻辑（单一事实源在设备）。
 *             XPaintDevice 五类接入（Image/Pixmap/Bitmap/Picture/Widget）
 *             中已启用 beginPainter 者可经此绑定；未启用（m_beginPainter
 *             ==NULL）返回 false。
 *             命名按 Qt 对齐：本入口即 QPainter::begin 的泛化设备入口
 *             （原名 XPainter_begin_device 已按「改名即删旧名」删除）。
 * @param self 绘制器指针。
 * @param device 目标绘制设备描述（*_paintDevice() 返回值）；NULL 返回 false。
 * @return 绑定成功返回 true。
 * @note       已有活动绑定时先拒绝并告警（与 begin_image/begin_picture
 *             同护栏，对标 Qt qpainter.cpp:1686-1689 的 qWarning 口径，
 *             需先 XPainter_end()）。设备所有权仍归调用方。
 */
bool XPainter_begin(XPainter* self, XPaintDevice* device);

/**
 * @brief      结束绘制：解除设备绑定、清空状态栈并恢复默认状态。
 * @param self 绘制器指针。
 * @return 原先处于活动状态且已解除绑定返回 true；未激活时返回 false。
 */
bool XPainter_end(XPainter* self);

/**
 * @brief      帧边界收口（窗口直通 keep-open 的决策点；flush 末尾调用）。
 * @details    [逐窗会话 P4 2026-11-25] 参数化：只收**本会话**的帧条目，
 *             并经 XGpuRenderBackend_endWindowFrame 弹一个活跃栈帧（P3：
 *             pop 永不销毁条目）。有本会话开帧条目时按驱动
 *             `framePressurePercent`（顶点/批缓冲压力）决定是否提前
 *             endFrame：压力 ≥ `XGPU_KEEPOPEN_VERTEX_PCT`
 *             （缺省 50，0=禁用）即在此**安全点**提交+呈现本帧完整内容，
 *             并清空本条目 keep-open 簿记，使下一 flush 重新 beginFrame
 *             （窗口持久渲染目标保留内容、顶点缓冲复位）。目的：keep-
 *             open 跨 flush 累积到容量上限后 record 拒绝 ⇒ 逐原语软件
 *             回退（单次画布 flush 4.27ms，占整帧 ~30%）。GL 无压力概念
 *             恒保持 keep-open，行为不变。不得在帧中途调用。
 * @param      gpuBackend 目标窗会话（XGpuRenderBackend_acquireForWindow
 *             所得；NULL 时无收口动作，仅弹栈）。
 */
void XPainter_closeWindowFrame(XGpuRenderBackend* gpuBackend);

/**
 * @brief      查询某 GPU 会话是否有未收口帧（只读；逐窗会话 P3 解耦用）。
 * @details    供 XGpuRenderBackend_releaseForWindow 的销毁判定双查之一
 *             （帧表查）：会话仍被帧簿记引用时不得销毁——否则 keep-open
 *             条目悬挂，后续 painter 使用即 UAF（2026-11-23 同型实锅
 *             XPainter.c:1361-1370 家族）。当前帧簿记为标量单槽（活跃
 *             会话+深度），本查询语义=「有开帧且活跃会话即 self」；
 *             16 槽表化（P4）落地后改为槽表 O(16) 扫描，语义不变。
 * @param      backend 目标会话；NULL 恒 false。
 * @return     true 该会话仍有开帧条目；false 无（可安全销毁）。
 */
bool XPainter_hasOpenFrame(const XGpuRenderBackend* backend);

/**
 * @brief      清除某 GPU 会话在帧簿记表中的全部槽位（会话销毁路径调用）。
 * @details    [逐窗会话 P3 2026-11-25] 会话销毁后其帧槽若不清除：
 *             ① 槽内 backend 悬挂——any_window_mode_open/slot 查找按
 *             地址比对会读到已释放内存（UAF）；
 *             ② 残留 windowMode=true 槽令 M8 门/离屏候选永久判「窗口帧
 *             进行中」，离屏绘制通道被永久封死。
 *             keep-open 常驻槽也在此一并清除——会话都没了，簿记无意义。
 *             供 XGpuRenderBackend_destroy 统一调用（覆盖 release 立即
 *             销毁/acquire 陈旧销毁/shutdown 遍历全部路径）。NULL 无副作用。
 * @param      backend 目标会话。
 */
void XPainter_forgetFrameSlots(const XGpuRenderBackend* backend);

/**
 * @brief      判断绘制器是否已绑定设备。
 * @param self 绘制器指针。
 * @return 已绑定返回 true。
 */
bool XPainter_isActive(const XPainter* self);

/**
 * @brief      返回当前绑定的设备指针。
 * @param self 绘制器指针。
 * @return XImage* / XPicture* 指针；未绑定时返回 NULL。
 */
void* XPainter_device(const XPainter* self);

/**
 * @brief      返回当前绘制设备的像素比（对标 QPaintDevice::devicePixelRatio）。
 * @details    绘制设备的 DPR 基础变换系数（XPainterState::m_devicePixelRatio，
 *             Qt QPainterPrivate::hidpiScaleTransform 的对应物）：begin_image
 *             时从目标图像元数据读定，末端折进设备变换（combinedTransform =
 *             world × view × dpr）。XGraphicsEffect 的 Device 取源用它把
 *             "设备物理像素"还原成"设备逻辑空间"再补边——对齐 Qt
 *             `info->painter->device()->devicePixelRatio()`
 *             （qgraphicsitem.cpp:11109-11110；pad 在设备逻辑空间求，
 *             位图物理尺寸再 ×dpr）。
 * @param self 绘制器指针。
 * @return 设备像素比；未绑定设备或值非法返回 1.0f。
 */
float XPainter_devicePixelRatio(const XPainter* self);

/* ========== 绘制操作（按当前 transform/clip/opacity 输出） ========== */

/**
 * @brief      绘制一条直线（对标 QPainter::drawLine）。
 * @param self 绘制器指针。
 * @param x1 起点 X 坐标。
 * @param y1 起点 Y 坐标。
 * @param x2 终点 X 坐标。
 * @param y2 终点 Y 坐标。
 * @return 绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_drawLine(XPainter* self, int x1, int y1, int x2, int y2);
/**
 * @brief      以两个点绘制一条直线的重载版本。
 * @param self 绘制器指针。
 * @param p1 起点；NULL 返回 false。
 * @param p2 终点；NULL 返回 false。
 * @return 绘制成功返回 true。
 */
bool XPainter_drawLine_2(XPainter* self, const XPoint* p1, const XPoint* p2);
/**
 * @brief      以浮点端点绘制一条直线（对标 QPainter::drawLine(const QLineF&)）。
 * @details    绑定 XImage 光栅设备时端点以浮点精度经过有效变换映射后
 *             取整到设备像素（缩放/旋转下不损失用户空间小数），与 int
 *             入口共用同一设备坐标画线实现；录制/自定义后端按整型
 *             契约取整用户坐标。NoPen 与虚线等画笔样式行为与 int
 *             入口一致。
 * @param self 绘制器指针。
 * @param x1 起点 X 坐标（浮点）。
 * @param y1 起点 Y 坐标（浮点）。
 * @param x2 终点 X 坐标（浮点）。
 * @param y2 终点 Y 坐标（浮点）。
 * @return 绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_drawLine_3(XPainter* self, float x1, float y1,
                         float x2, float y2);

/**
 * @brief      绘制一个点（用当前画笔）。
 * @details    按零长度线落地，AA 下保持硬边（批次九约定，对标 Qt：图表
 *             标记点保持锐利；如需圆点用 drawEllipse_2）。
 * @param self 绘制器指针。
 * @param x 点 X 坐标。
 * @param y 点 Y 坐标。
 * @return 绘制成功返回 true。
 */
bool XPainter_drawPoint(XPainter* self, int x, int y);
/**
 * @brief      以点结构绘制一个点的重载版本。
 * @param self 绘制器指针。
 * @param point 点指针；NULL 返回 false。
 * @return 绘制成功返回 true。
 */
bool XPainter_drawPoint_2(XPainter* self, const XPoint* point);

/**
 * @brief      绘制矩形（先用当前画刷填充，再用当前画笔描边，对标
 *             QPainter::drawRect）。
 * @param self 绘制器指针。
 * @param rect 矩形；NULL 或宽高同时为零时视为无操作返回 true；仅一轴为零
 *             时仍按 Qt 的退化矩形规则绘制一条线，负尺寸按几何边规范化。
 * @return 绘制成功返回 true；默认 NoBrush 时只绘制边框。
 */
bool XPainter_drawRect(XPainter* self, const XRect* rect);

/**
 * @brief      以浮点坐标绘制矩形（对标 QPainter::drawRect(const QRectF&)）。
 * @details    先用当前画刷填充（浮点外接矩形走多边形扫描填充，纯色与
 *             渐变同一管线），再用当前画笔沿四条边描边（经浮点画线
 *             入口）。负宽/高按 QRectF::normalized 规则交换几何边，
 *             双零尺寸视为无操作返回 true，非有限坐标不产生可见输出。
 * @param self 绘制器指针。
 * @param x 左上角 X 坐标（浮点；可为几何边形式）。
 * @param y 左上角 Y 坐标（浮点）。
 * @param width 宽度（浮点；可为负）。
 * @param height 高度（浮点；可为负）。
 * @return 绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_drawRect_2(XPainter* self, float x, float y,
                         float width, float height);

/**
 * @brief      批量绘制矩形（对标 QPainter::drawRects）。
 * @param self 绘制器指针。
 * @param rects 矩形数组；NULL 或 count<=0 视为无操作返回 true。
 * @param rectCount 矩形数量。
 * @return 全部绘制成功返回 true；未绑定设备或任一绘制失败返回 false。
 */
bool XPainter_drawRects(XPainter* self, const XRect* rects, int rectCount);

/**
 * @brief      批量绘制直线（对标 QPainter::drawLines(QPoint*, lineCount)）。
 * @param self 绘制器指针。
 * @param pointPairs 线段端点数组，每两个 XPoint 组成一条线；
 *                   NULL 或 pairCount<=0 视为无操作返回 true。
 * @param pairCount 线段数量。
 * @return 全部绘制成功返回 true；未绑定设备或任一绘制失败返回 false。
 */
bool XPainter_drawLines(XPainter* self, const XPoint* pointPairs, int pairCount);

/**
 * @brief      填充矩形（对标 QPainter::fillRect，显式颜色）。
 * @param self 绘制器指针。
 * @param rect 矩形；NULL 返回 false；宽高任一为零时无操作返回 true，负宽/高
 *             按 Qt QRect 的几何边交换后填充。
 * @param color ARGB32 填充颜色。
 * @return 填充成功返回 true；当前画刷为 NoBrush 时按 Qt 语义成功但不写像素。
 */
bool XPainter_fillRect(XPainter* self, const XRect* rect, uint32_t color);
/**
 * @brief      用当前画刷填充矩形的重载版本。
 * @param self 绘制器指针。
 * @param rect 矩形；NULL 返回 false；宽高任一为零时无操作返回 true，负宽/高
 *             按 Qt QRect 的几何边交换后使用当前画刷填充。
 * @return 填充成功返回 true；支持当前画刷的 NoBrush、纯色和渐变样式。
 */
bool XPainter_fillRect_2(XPainter* self, const XRect* rect);

/**
 * @brief      用背景画刷擦除矩形区域（对标 QPainter::eraseRect）。
 * @param self 绘制器指针。
 * @param rect 目标矩形；NULL 返回 false，空矩形视为无操作返回 true。
 * @return 成功返回 true；未绑定设备返回 false。
 */
bool XPainter_eraseRect(XPainter* self, const XRect* rect);

/**
 * @brief      绘制图像（对标 QPainter::drawImage，最近邻采样）。
 * @details    图像设备像素比有效且绑定 XImage 光栅设备时，物理宽高
 *             会按 devicePixelRatio 换算为逻辑目标尺寸；绑定 XPicture
 *             时保留原始图像与坐标，回放到光栅设备后再执行该换算。
 * @param self 绘制器指针。
 * @param image 源图像；NULL 返回 false，空图像视为无操作返回 true。
 * @param x 目标左上角 X 坐标。
 * @param y 目标左上角 Y 坐标。
 * @return 绘制成功返回 true。
 */
bool XPainter_drawImage(XPainter* self, const XImage* image, int x, int y);
/**
 * @brief      以位置点绘制图像的重载版本。
 * @param self 绘制器指针。
 * @param image 源图像；NULL 返回 false，空图像视为无操作返回 true。
 * @param pos 目标左上角位置；NULL 返回 false。
 * @return 绘制成功返回 true。
 */
bool XPainter_drawImage_2(XPainter* self, const XImage* image, const XPoint* pos);

#if XPAINTER_IMAGE_RECT_ON
/**
 * @brief      把源图像指定区域缩放绘制到目标矩形（对标 Qt 6.8
 *             QPainter::drawImage(int x, int y, int w, int h,
 *             const QImage&, int sx, int sy, int sw, int sh)）。
 * @details    目标矩形 (x,y,w,h) 使用绘制器逻辑坐标，源矩形
 *             (sx,sy,sw,sh) 使用图像物理像素坐标。负目标宽高按 Qt
 *             规则改用源区域尺寸（除以图像设备像素比），非正源宽高
 *             表示取到图像边缘，源越界按比例裁剪并同步调整目标区域，
 *             全部由 drawImageRect 的 Qt 规则预处理承担；软件光栅下
 *             缩放采样受 SmoothPixmapTransform 渲染提示控制（开启且
 *             非整倍 1:1 时双线性，否则最近邻）。
 * @param self 绘制器指针。
 * @param x 目标左上角 X 坐标。
 * @param y 目标左上角 Y 坐标。
 * @param width 目标宽度；负值表示按源区域尺寸绘制。
 * @param height 目标高度；负值表示按源区域尺寸绘制。
 * @param image 源图像；NULL 返回 false，空图像视为无操作返回 true。
 * @param sx 源区域左上角 X（像素）。
 * @param sy 源区域左上角 Y（像素）。
 * @param sw 源区域宽度；非正值表示取到图像右边缘。
 * @param sh 源区域高度；非正值表示取到图像下边缘。
 * @return 绘制成功返回 true。
 */
bool XPainter_drawImage_3(XPainter* self, int x, int y, int width, int height,
                          const XImage* image, int sx, int sy, int sw, int sh);
#endif /* XPAINTER_IMAGE_RECT_ON */

#if XPAINTER_PIXMAP_ON
/**
 * @brief      在指定位置绘制像素图（对标 Qt 6.8 QPainter::drawPixmap）。
 * @details    实现通过 XPixmap_toImage 复用 XImage 绘制后端；设备像素比
 *             大于 0 时，像素图物理尺寸按 ratio 换算为逻辑目标尺寸，
 *             与 Qt 的高分辨率像素图规则一致。空像素图是成功的无操作，
 *             空指针或未激活绘制器按本库布尔接口约定返回 false。
 * @param self   绘制器指针。
 * @param pixmap 源像素图；不取得所有权。
 * @param x      逻辑目标左上角 X 坐标。
 * @param y      逻辑目标左上角 Y 坐标。
 * @return 绘制成功或空像素图无操作返回 true。
 */
bool XPainter_drawPixmap(XPainter* self, const XPixmap* pixmap, int x, int y);
/**
 * @brief      以位置点绘制像素图的重载版本。
 * @param self   绘制器指针。
 * @param pixmap 源像素图；不取得所有权。
 * @param pos    逻辑目标左上角位置；NULL 返回 false。
 * @return 绘制成功返回 true。
 */
bool XPainter_drawPixmap_2(XPainter* self, const XPixmap* pixmap,
                           const XPoint* pos);
#if XPAINTER_IMAGE_RECT_ON
/**
 * @brief      把像素图源矩形缩放绘制到目标矩形（对标 Qt
 *             QPainter::drawPixmap(const QRect&, const QPixmap&, const QRect&)）。
 * @details    源矩形使用像素图物理像素坐标；目标矩形使用绘制器逻辑坐标。
 *             负目标尺寸、非正源尺寸和越界裁剪复用 XPainter_drawImageRect
 *             的 Qt 规则。像素图设备像素比仅影响点位置重载的默认目标尺寸。
 *             命名按 Qt 对齐：本入口即 QPainter::drawPixmap(QRectF, QPixmap,
 *             QRectF) 的矩形重载（原名 XPainter_drawPixmapRect 已按
 *             「改名即删旧名」删除）。
 * @param self       绘制器指针。
 * @param targetRect 逻辑目标矩形；NULL 返回 false。
 * @param pixmap     源像素图；NULL 返回 false。
 * @param sourceRect 源物理像素矩形；NULL 返回 false。
 * @return 绘制成功或空像素图无操作返回 true。
 */
bool XPainter_drawPixmap_4(XPainter* self, const XRect* targetRect,
                             const XPixmap* pixmap,
                             const XRect* sourceRect);

/**
 * @brief      把像素图源矩形缩放绘制到目标矩形（对标 Qt 6.8
 *             QPainter::drawPixmap(int x, int y, int w, int h,
 *             const QPixmap&, int sx, int sy, int sw, int sh)）。
 * @details    与 XPainter_drawPixmap_4 同构的 9 参整型便捷重载：目标
 *             (x,y,w,h) 为绘制器逻辑坐标，源 (sx,sy,sw,sh) 为像素图
 *             物理像素坐标；负目标尺寸、非正源尺寸与越界裁剪沿用
 *             XPainter_drawImageRect 的 Qt 规则，缩放采样受
 *             SmoothPixmapTransform 渲染提示控制。
 * @param self   绘制器指针。
 * @param x      目标左上角 X 坐标。
 * @param y      目标左上角 Y 坐标。
 * @param width  目标宽度；负值表示按源区域尺寸绘制。
 * @param height 目标高度；负值表示按源区域尺寸绘制。
 * @param pixmap 源像素图；NULL 返回 false，空像素图无操作返回 true。
 * @param sx 源区域左上角 X（物理像素）。
 * @param sy 源区域左上角 Y（物理像素）。
 * @param sw 源区域宽度；非正值表示取到右边缘。
 * @param sh 源区域高度；非正值表示取到下边缘。
 * @return 绘制成功或空像素图无操作返回 true。
 */
bool XPainter_drawPixmap_3(XPainter* self, int x, int y, int width, int height,
                           const XPixmap* pixmap, int sx, int sy, int sw,
                           int sh);
#endif /* XPAINTER_IMAGE_RECT_ON */

#if XPAINTER_TILED_PIXMAP_ON
/**
 * @brief      在目标矩形内重复平铺像素图（对标 Qt 6.8
 *             QPainter::drawTiledPixmap）。
 * @details    偏移量位于绘制器逻辑坐标系，与像素图设备像素比无关；偏移
 *             会按逻辑 tile 尺寸取模，负值向后环绕。实现把像素图转换为
 *             XImage，并通过 drawImageRect 逐块绘制，因此继承当前变换、
 *             裁剪、透明度和合成模式。目标矩形使用半开区间 [x,x+w)×[y,y+h)，
 *             非正宽高视为空操作。该能力同时依赖像素图和目标/源矩形开关，
 *             关闭任一开关即可从嵌入式固件裁剪掉。
 * @param self   绘制器指针；NULL 返回 false。
 * @param rect   逻辑目标矩形；NULL 返回 false，非正宽高返回 true。
 * @param pixmap 源像素图；不取得所有权；空像素图返回 true。
 * @param offset 逻辑平铺偏移；可为 NULL，等价于 (0,0)。
 * @return 绘制成功或空目标/空像素图无操作返回 true；输入指针无效或
 *         当前绘制器未绑定设备时返回 false。
 */
bool XPainter_drawTiledPixmap(XPainter* self, const XRect* rect,
                              const XPixmap* pixmap,
                              const XPoint* offset);
#endif /* XPAINTER_TILED_PIXMAP_ON */
#endif /* XPAINTER_PIXMAP_ON */

#if XPAINTER_IMAGE_RECT_ON
/**
 * @brief      在目标矩形内绘制源图像的指定区域（对标 Qt 6.8
 *             QPainter::drawImage(const QRect&, const QImage&, const QRect&)）。
 * @details    目标矩形和源矩形均使用像素坐标；软件光栅后端采用最近邻
 *             采样并保留当前变换、裁剪、透明度和合成模式。目标宽高为负
 *             时按 Qt 规则改用源区域尺寸，源宽高为非正值时取到图像边缘；
 *             源矩形越界部分按比例裁剪并同步调整目标区域。目标宽高为零、
 *             源区域裁剪后为空或图像为空时无操作并返回 true。
 * @param self       绘制器指针。
 * @param targetRect 目标矩形；NULL 返回 false。
 * @param image      源图像；NULL 返回 false。
 * @param sourceRect 源图像矩形；NULL 返回 false。
 * @return 绘制成功返回 true；未绑定设备、矩阵不可逆或回调失败返回 false。
 */
bool XPainter_drawImageRect(XPainter* self, const XRect* targetRect,
                            const XImage* image,
                            const XRect* sourceRect);
#endif /* XPAINTER_IMAGE_RECT_ON */

/**
 * @brief      在指定位置回放绘图记录（对标 QPainter::drawPicture）。
 * @details    内部 save + translate(x,y) + XPicture_play + restore，
 *             不影响调用者后续绘制的变换与状态。
 * @param self 绘制器指针。
 * @param picture 绘图记录；NULL 返回 false，空记录视为无操作返回 true。
 * @param x 目标左上角 X 坐标。
 * @param y 目标左上角 Y 坐标。
 * @return 回放成功返回 true；未绑定设备返回 false。
 */
bool XPainter_drawPicture(XPainter* self, const XPicture* picture, int x, int y);

#if XPAINTER_SHAPE_ON

/**
 * @brief      绘制椭圆（对标 QPainter::drawEllipse）。
 * @param self 绘制器指针。
 * @param rect 外接矩形；NULL 返回 false，空矩形视为无操作返回 true。
 * @return 绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_drawEllipse(XPainter* self, const XRect* rect);

/**
 * @brief      以中心点与半径绘制椭圆（对标 QPainter::drawEllipse(const
 *             QRectF&) 的浮点几何，中心+半径形式）。
 * @details    绑定 XImage 光栅设备且无形状高层回调时，中心/半径以浮点
 *             精度直接采样（与 drawEllipse 软件分支同源：64 段填充 +
 *             32 段描边），经过既有变换/裁剪/透明度/合成管线；录制或
 *             GPU 形状回调按整型外接矩形契约取整后复用 drawEllipse。
 *             负半径按 QRectF::normalized 规则取正，非正半径视为无操作
 *             返回 true，非有限坐标不产生可见输出。
 * @param self 绘制器指针。
 * @param cx 圆心 X 坐标（浮点）。
 * @param cy 圆心 Y 坐标（浮点）。
 * @param rx X 方向半径（浮点）。
 * @param ry Y 方向半径（浮点）。
 * @return 绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_drawEllipse_2(XPainter* self, float cx, float cy,
                            float rx, float ry);

/**
 * @brief      绘制圆弧（对标 QPainter::drawArc）。
 * @param self 绘制器指针。
 * @param rect 外接矩形；NULL 返回 false，空矩形视为无操作返回 true。
 * @param startAngle 起始角，1/16 度。
 * @param spanAngle 跨越角，1/16 度；0 视为无操作返回 true。
 * @return 绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_drawArc(XPainter* self, const XRect* rect,
                      int startAngle, int spanAngle);

/**
 * @brief      绘制扇形（对标 QPainter::drawPie）。
 * @param self 绘制器指针。
 * @param rect 外接矩形；NULL 返回 false，空矩形视为无操作返回 true。
 * @param startAngle 起始角，1/16 度。
 * @param spanAngle 跨越角，1/16 度；0 视为无操作返回 true。
 * @return 绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_drawPie(XPainter* self, const XRect* rect,
                      int startAngle, int spanAngle);

/**
 * @brief      绘制弦形（对标 QPainter::drawChord）。
 * @param self 绘制器指针。
 * @param rect 外接矩形；NULL 返回 false，空矩形视为无操作返回 true。
 * @param startAngle 起始角，1/16 度。
 * @param spanAngle 跨越角，1/16 度；0 视为无操作返回 true。
 * @return 绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_drawChord(XPainter* self, const XRect* rect,
                        int startAngle, int spanAngle);

/**
 * @brief      绘制圆角矩形（对标 QPainter::drawRoundedRect）。
 * @param self 绘制器指针。
 * @param rect 目标矩形；NULL 返回 false，空矩形视为无操作返回 true。
 * @param xRadius X 方向圆角半径；小于等于 0 时退化为普通矩形。
 * @param yRadius Y 方向圆角半径；小于等于 0 时退化为普通矩形。
 * @return 绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_drawRoundedRect(XPainter* self, const XRect* rect,
                              int xRadius, int yRadius);

#endif /* XPAINTER_SHAPE_ON */

#if XPAINTER_POLYGON_ON

/**
 * @brief      绘制折线（对标 QPainter::drawPolyline）。
 * @param self 绘制器指针。
 * @param points 顶点数组；NULL 或 count<2 视为无操作返回 true。
 * @param count 顶点数量。
 * @return 绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_drawPolyline(XPainter* self, const XPoint* points, int count);

/**
 * @brief      绘制多边形（对标 QPainter::drawPolygon）。
 * @param self 绘制器指针。
 * @param points 顶点数组；NULL 或 count<2 视为无操作返回 true。
 * @param count 顶点数量。
 * @param fillRule 填充规则（对标 Qt::FillRule）。
 * @return 绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_drawPolygon(XPainter* self, const XPoint* points, int count,
                          XPainterFillRule fillRule);

/**
 * @brief      绘制凸多边形（对标 QPainter::drawConvexPolygon）。
 * @details    Qt 的该接口始终用当前画刷填充、当前画笔描边，因此无填充
 *             参数；内部当前复用 drawPolygon 的扫描线实现，不区分凸凹性。
 * @param self 绘制器指针。
 * @param points 顶点数组；NULL 或 count<2 视为无操作返回 true。
 * @param count 顶点数量。
 * @return 成功返回 true。
 */
bool XPainter_drawConvexPolygon(XPainter* self, const XPoint* points,
                                int count);

/**
 * @brief      绘制点集（对标 QPainter::drawPoints）。
 * @param self 绘制器指针。
 * @param points 点数组；NULL 或 count<=0 视为无操作返回 true。
 * @param count 点数量。
 * @return 全部绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_drawPoints(XPainter* self, const XPoint* points, int count);

#endif /* XPAINTER_POLYGON_ON */

#if XPAINTER_PATH_ON
/* ========== 路径对象与绘制（对标 Qt 6.8 QPainterPath / QPainter::drawPath） ========== */

/** @brief 路径元素类型（对标 QPainterPath::ElementType 的常用子集）。 */
typedef enum XPainterPathElementType
{
    XPainterPathElement_MoveTo = 0,       /**< 移动当前位置。 */
    XPainterPathElement_LineTo = 1,       /**< 直线段。 */
    XPainterPathElement_CurveTo = 2,      /**< 三次曲线第一控制点。 */
    XPainterPathElement_CurveToData = 3   /**< 三次曲线第二控制点或终点。 */
} XPainterPathElementType;

/** @brief 路径元素（固定三组坐标，插值语义随类型变化）。
 *  - MoveTo/LineTo：目标点在 m_x1/m_y1；
 *  - CurveTo：第一控制点在 m_x1/m_y1；
 *  - CurveToData：第二控制点或终点在 m_x1/m_y1；其余字段保留为零。
 *   一个完整三次曲线由 CurveTo、CurveToData、CurveToData 连续三元素组成，
 *   与 Qt 的 QPainterPath::ElementType 序列一致。 */
typedef struct XPainterPathElement
{
    XPainterPathElementType m_type; /**< 元素类型。 */
    float m_x1, m_y1;               /**< 第一组坐标。 */
    float m_x2, m_y2;               /**< 第二组坐标。 */
    float m_x3, m_y3;               /**< 第三组坐标。 */
} XPainterPathElement;

/**
 * @brief      动态路径对象（对标 QPainterPath 的最小嵌入子集）。
 * @note       内部用动态数组存储元素，使用后必须 XPainterPath_deinit；
 *             支持 moveTo/lineTo/quadTo/cubicTo/closeSubpath 与
 *             addRect/addEllipse 便捷构造，路径元素与 Qt 口径一致。
 */
typedef struct XPainterPath
{
    int m_elementCount;        /**< 元素数量。 */
    int m_elementCapacity;     /**< 容量（内部维护）。 */
    XPainterPathElement* m_elements; /**< 元素数组。 */
    float m_currentX, m_currentY;    /**< 当前点。 */
    float m_subpathStartX, m_subpathStartY; /**< 当前子路径起点。 */
    bool m_requireMoveTo;       /**< 闭合后下一段曲线是否需隐式追加 MoveTo。 */
    XPainterFillRule m_fillRule; /**< 填充规则（对标 QPainterPath::fillRule；
                                      默认 OddEvenFill，与 Qt 默认一致）。 */
} XPainterPath;

/**
 * @brief 初始化空路径。
 * @param self 路径指针；NULL 直接返回。
 */
void XPainterPath_init(XPainterPath* self);
/**
 * @brief 释放路径内部动态数组。
 * @param self 路径指针；NULL 直接返回。
 */
void XPainterPath_deinit(XPainterPath* self);
/**
 * @brief 移动当前位置并把当前子路径起点设为 (x,y)（对标 moveTo）。
 * @return 成功返回 true；内存不足返回 false。
 */
bool XPainterPath_moveTo(XPainterPath* self, float x, float y);
/**
 * @brief 追加直线段到 (x,y)（对标 lineTo）。空路径以 (0,0) 为隐式起点。
 * @return 成功返回 true；内存不足返回 false；无效浮点坐标按 Qt 语义忽略。
 */
bool XPainterPath_lineTo(XPainterPath* self, float x, float y);
/**
 * @brief 追加二次贝塞尔曲线段（对标 quadTo）。空路径以 (0,0) 为隐式起点；
 *        内部按 Qt 公式转换为 CurveTo、CurveToData、CurveToData 三元素。
 * @return 成功返回 true；内存不足返回 false；无效浮点坐标按 Qt 语义忽略。
 */
bool XPainterPath_quadTo(XPainterPath* self, float cx, float cy,
                         float x, float y);
/**
 * @brief 追加三次贝塞尔曲线段（对标 cubicTo）。空路径以 (0,0) 为隐式起点；
 *        内部追加 CurveTo、CurveToData、CurveToData 三元素。
 * @return 成功返回 true；内存不足返回 false；无效浮点坐标按 Qt 语义忽略。
 */
bool XPainterPath_cubicTo(XPainterPath* self, float c1x, float c1y,
                          float c2x, float c2y, float x, float y);
/**
 * @brief 闭合当前子路径（必要时追加回起点的 LineTo，后续追加段隐式新起点；
 *        对标 closeSubpath）。空路径无操作。
 * @return 成功返回 true；内存不足返回 false。
 */
bool XPainterPath_closeSubpath(XPainterPath* self);
/**
 * @brief 追加一个矩形子路径（MoveTo→LineTo×3→Close）；宽高均为零时无操作，
 *        单轴为零或负值仍保留 Qt 的退化/反向几何。
 * @return 成功返回 true；内存不足返回 false。
 */
bool XPainterPath_addRect(XPainterPath* self, const XRect* rect);
/**
 * @brief 追加一个椭圆子路径（按 64 段折线逼近圆弧）；宽高同时为零时无操作，
 *        负尺寸或单轴零尺寸仍保留 Qt 的退化/反向几何。
 * @return 成功返回 true；内存不足返回 false。
 */
bool XPainterPath_addEllipse(XPainterPath* self, const XRect* rect);
/** @brief 返回路径元素数量。 */
int XPainterPath_elementCount(const XPainterPath* self);
/** @brief 查询当前点坐标；outX/outY 可为 NULL。 */
void XPainterPath_currentPosition(const XPainterPath* self,
                                  float* x, float* y);
/**
 * @brief 设置路径填充规则（对标 QPainterPath::setFillRule）。
 * @details 取值与 Qt::FillRule 一致（OddEven=0、Winding=1）；
 *          非法值回退 OddEvenFill，与 drawPolygon 同口径。
 */
void XPainterPath_setFillRule(XPainterPath* self, XPainterFillRule rule);
/** @brief 查询填充规则（对标 QPainterPath::fillRule）。 @param self 目标路径指针。 @return 填充规则。 */
XPainterFillRule XPainterPath_fillRule(const XPainterPath* self);

/* ==================== 容量与清空（对标 QPainterPath） ==================== */

/** @brief 清空全部元素并复位当前点（对标 clear）。 @param self 目标路径指针。 @return 无返回值。 */
void XPainterPath_clear(XPainterPath* self);
/** @brief 预分配元素容量（对标 reserve）。 @param self 目标路径指针。 @param size 期望容量（不小于已有元素数）。 @return 无返回值。 */
void XPainterPath_reserve(XPainterPath* self, int size);
/** @brief 查询当前容量（对标 capacity）。 @param self 目标路径指针。 @return 容量。 */
int XPainterPath_capacity(const XPainterPath* self);
/** @brief 路径是否为空（对标 isEmpty）。 @param self 目标路径指针。 @return 无元素返回 true。 */
bool XPainterPath_isEmpty(const XPainterPath* self);

/* ==================== 圆弧与曲线（对标 QPainterPath） ==================== */

/** @brief 圆弧移动到 startAngle 处的起点（对标 arcMoveTo）。
 * @param self 目标路径指针。
 * @param rect 椭圆包围盒。
 * @param angle 起始角（度，逆时针为正）。
 * @return 无返回值。
 */
void XPainterPath_arcMoveTo(XPainterPath* self, const XRect* rect, float angle);
/** @brief 追加一段圆弧（对标 arcTo）。
 * @param self 目标路径指针。
 * @param rect 椭圆包围盒。
 * @param startAngle 起始角（度）。
 * @param arcLength 扫掠角（度，正为逆时针）。
 * @return 无返回值。
 */
void XPainterPath_arcTo(XPainterPath* self, const XRect* rect,
                        float startAngle, float arcLength);

/* ==================== 图元追加（对标 QPainterPath） ==================== */

/** @brief 追加多边形（对标 addPolygon）。
 * @param self 目标路径指针。
 * @param points 顶点数组（借用）。
 * @param count 顶点数。
 * @param close 是否闭合。
 * @return 无返回值。
 */
void XPainterPath_addPolygon(XPainterPath* self, const XPointF* points,
                             int count, bool close);
/** @brief 追加另一条路径（对标 addPath）。 @param self 目标路径指针。 @param other 源路径（借用）。 @return 无返回值。 */
void XPainterPath_addPath(XPainterPath* self, const XPainterPath* other);
/** @brief 用直线连接另一条路径（对标 connectPath）。
 * @param self 目标路径指针。
 * @param other 源路径（借用）。
 * @return 无返回值。
 */
void XPainterPath_connectPath(XPainterPath* self, const XPainterPath* other);
/** @brief 追加圆角矩形（对标 addRoundedRect）。
 * @param self 目标路径指针。
 * @param rect 矩形。
 * @param xRadius X 方向圆角半径。
 * @param yRadius Y 方向圆角半径。
 * @return 无返回值。
 */
void XPainterPath_addRoundedRect(XPainterPath* self, const XRect* rect,
                                 float xRadius, float yRadius);

/* ==================== 几何变换与度量（对标 QPainterPath） ==================== */

/** @brief 平移整条路径（对标 translate）。 @param self 目标路径指针。 @param dx X 偏移。 @param dy Y 偏移。 @return 无返回值。 */
void XPainterPath_translate(XPainterPath* self, float dx, float dy);
/** @brief 查询控制点包围盒（对标 controlPointRect；含控制点，比 boundingRect 大）。
 * @param self 目标路径指针。
 * @param out 输出矩形；调用方提供存储。
 * @return 无返回值。
 */
void XPainterPath_controlPointRect(const XPainterPath* self, XRectF* out);
/** @brief 查询路径总长度（对标 length；曲线按细分逼近）。 @param self 目标路径指针。 @return 总长度。 */
float XPainterPath_length(const XPainterPath* self);
/** @brief 由弧长比例反查百分比（对标 percentAtLength）。 @param self 目标路径指针。 @param t 弧长。 @return 百分比 0..1。 */
float XPainterPath_percentAtLength(const XPainterPath* self, float t);
/** @brief 按百分比取路径上的点（对标 pointAtPercent）。
 * @param self 目标路径指针。
 * @param t 百分比 0..1（越界钳位）。
 * @param x 输出 X；可空。
 * @param y 输出 Y；可空。
 * @return 无返回值。
 */
void XPainterPath_pointAtPercent(const XPainterPath* self, float t,
                                 float* x, float* y);
/** @brief 按百分比取切线角度（度；对标 angleAtPercent）。
 * @param self 目标路径指针。
 * @param t 百分比 0..1。
 * @return 角度（度）。
 */
float XPainterPath_angleAtPercent(const XPainterPath* self, float t);
/** @brief 按百分比取切线斜率（对标 slopeAtPercent）。 @param self 目标路径指针。 @param t 百分比 0..1。 @return 斜率。 */
float XPainterPath_slopeAtPercent(const XPainterPath* self, float t);

/* ==================== 元素访问（对标 QPainterPath） ==================== */

/** @brief 读取指定元素（对标 elementAt）。
 * @param self 目标路径指针。
 * @param index 元素下标。
 * @param out 输出元素；调用方提供存储。
 * @return 越界返回 false。
 */
bool XPainterPath_elementAt(const XPainterPath* self, int index,
                            XPainterPathElement* out);
/** @brief 就地修改元素坐标（对标 setElementPositionAt）。
 * @param self 目标路径指针。
 * @param index 元素下标。
 * @param x 新 X。
 * @param y 新 Y。
 * @return 越界返回 false。
 */
bool XPainterPath_setElementPositionAt(XPainterPath* self, int index,
                                       float x, float y);

/* ==================== 命中测试（对标 QPainterPath） ==================== */

/** @brief 点是否在路径内部（对标 contains(QPointF)）。
 * @param self 目标路径指针。
 * @param x 点 X。
 * @param y 点 Y。
 * @return 在内部返回 true。
 */
bool XPainterPath_containsPoint(const XPainterPath* self, float x, float y);
/** @brief 路径是否与矩形相交（对标 intersects(QRectF)）。
 * @param self 目标路径指针。
 * @param rect 查询矩形。
 * @return 相交返回 true。
 */
bool XPainterPath_intersectsRect(const XPainterPath* self, const XRect* rect);
/** @brief 矩形是否完全在路径内部（对标 contains(QRectF)）。
 * @param self 目标路径指针。
 * @param rect 查询矩形。
 * @return 完全包含返回 true。
 */
bool XPainterPath_containsRect(const XPainterPath* self, const XRect* rect);

/* ==================== 转多边形（对标 QPainterPath） ==================== */

/** @brief 把每个子路径转成多边形（对标 toSubpathPolygons；曲线细分）。
 * @param self 目标路径指针。
 * @param out 输出点缓冲（调用方提供；各子路径首尾相接存放）。
 * @param maxPoints 缓冲容量。
 * @param counts 输出每个子路径的点数（可空）。
 * @param maxSubpaths counts 容量。
 * @return 实际写入的总点数。
 */
int XPainterPath_toSubpathPolygons(const XPainterPath* self, XPointF* out,
                                   int maxPoints, int* counts,
                                   int maxSubpaths);
/** @brief 追加文本字形轮廓（对标 QPainterPath::addText）。
 * @details 逐字符取轮廓字形（XFontFace_loadOutlineGlyphScaled_base），
 *          经 XFontOutlineSink 回调直接写入本路径；字符按 advance 水平推进。
 *          点阵字体（无轮廓）返回 false 且路径不变。
 * @param self 目标路径指针。
 * @param x 基线起点 X。
 * @param y 基线起点 Y。
 * @param font 字体（借用，不转移所有权）。
 * @param utf8 文本（UTF-8，借用）。
 * @return 至少写入一个字形返回 true。
 */
bool XPainterPath_addText(XPainterPath* self, float x, float y,
                          const XFont* font, const char* utf8);
/** @brief 追加区域轮廓（对标 QPainterPath::addRegion）。
 * @details 区域由若干矩形组成；每个矩形作为独立闭合子路径追加
 *          （联合区域下 OddEven/Winding 规则均可正确填充）。
 * @param self 目标路径指针。
 * @param region 区域（借用，不转移所有权）。
 * @return 无返回值。
 */
void XPainterPath_addRegion(XPainterPath* self, const XRegion* region);
/** @brief 把路径转成填充多边形（对标 toFillPolygons；自交路径拆分）。
 * @param self 目标路径指针。
 * @param out 输出点缓冲（调用方提供）。
 * @param maxPoints 缓冲容量。
 * @param counts 输出每段点数（可空）。
 * @param maxSubpaths counts 容量。
 * @return 实际写入的总点数。
 */
int XPainterPath_toFillPolygons(const XPainterPath* self, XPointF* out,
                                int maxPoints, int* counts, int maxSubpaths);

/** @brief 查询路径填充规则（对标 QPainterPath::fillRule）。 */
XPainterFillRule XPainterPath_fillRule(const XPainterPath* self);
/**
 * @brief      计算路径的包围矩形（对标 QPainterPath::boundingRect，
 *             Qt 6.8 qpainterpath.cpp:1444-1453 + 3291-3332）。
 * @details    直线段与端点取精确坐标；三次贝塞尔曲线按导数极值求解
 *             精确包围盒（Qt 侧 qt_painterpath_bezier_extrema 同口径），
 *             而非控制点包围盒（后者是 controlPointRect 的口径）。
 * @param self 路径指针；为空或无元素时输出零矩形。
 * @param out  输出包围矩形；可为 NULL（此时不计算）。
 * @return     无返回值。
 */
void XPainterPath_boundingRect(const XPainterPath* self, XRectF* out);

/**
 * @brief      绘制路径：填充部分走当前画刷，轮廓走当前画笔（对标 drawPath）。
 * @param self 绘制器指针。
 * @param path 路径对象；NULL 视为无操作返回 true。
 * @return 绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_drawPath(XPainter* self, const XPainterPath* path);
/**
 * @brief      仅填充路径内部（对标 fillPath）。
 * @param self 绘制器指针。
 * @param path 路径对象；NULL 视为无操作返回 true。
 * @return 绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_fillPath(XPainter* self, const XPainterPath* path);
/**
 * @brief      仅描边路径（对标 strokePath）。
 * @param self 绘制器指针。
 * @param path 路径对象；NULL 视为无操作返回 true。
 * @return 绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_strokePath(XPainter* self, const XPainterPath* path);
#endif /* XPAINTER_PATH_ON */

/* ========== 内置点阵文本（对标 QPainter::drawText 最小字集，字体由 XFont 选择） ========== */

/**
 * @brief      在矩形区域内按对齐/换行标志绘制文本（对标 Qt 6.8
 *             QPainter::drawText(const QRect&, int, const QString&)）。
 * @details    使用绘制器当前字体；返回 false 表示设备无效或输入为空。
 * @param self  绘制器指针。
 * @param rect  文本布局矩形；NULL 或宽度/高度非正时直接返回 true。
 * @param flags XPAINTER_TEXT_* 位组合（对齐、换行、裁剪标志）。
 * @param utf8  UTF-8 文本；NULL 或空字符串返回 true。
 * @param color ARGB32 文本颜色。
 * @return true 表示调用可接受；false 表示绘制器未绑定有效设备。
 */
bool XPainter_drawTextRect(XPainter* self, const XRect* rect, uint32_t flags,
                           const char* utf8, uint32_t color);
/**
 * @brief      在矩形区域内按对齐/换行标志绘制文本并回填文本包围矩形
 *             （对标 Qt 6.8 QPainter::drawText(const QRectF&, int,
 *             const QString&, QRectF *br)，qpainter.h:288-296）。
 * @details    br 非空时回填「包住整段文本的包围矩形」（Qt 侧由
 *             qt_format_text 与绘制同一次布局算出）；本实现复用
 *             XPainter_boundingRect 的同一口径。br 为 NULL 时行为与
 *             XPainter_drawTextRect 完全一致。
 * @param self 绘制器指针。
 * @param rect 文本布局矩形；NULL 或宽度/高度非正时直接返回 true。
 * @param flags XPAINTER_TEXT_* 位组合（对齐、换行、裁剪标志）。
 * @param utf8 UTF-8 文本；NULL 或空字符串返回 true。
 * @param color ARGB32 文本颜色。
 * @param br 文本包围矩形出参；可为 NULL。
 * @return true 表示调用可接受；false 表示绘制器未绑定有效设备。
 */
bool XPainter_drawTextRect_2(XPainter* self, const XRect* rect, uint32_t flags,
                              const char* utf8, uint32_t color, XRect* br);

/**
 * @brief      绘制一行点阵文本（对标 QPainter::drawText 的单行子集）。
 * @details    使用当前 XFont，x 为首字形左上角，baselineY 为基线；遇换行符停止，
 *             控制字符占位但不绘制，输出仍受当前变换、裁剪和透明度状态约束。
 * @param self 绘制器指针。
 * @param x 字形左上角 X 坐标。
 * @param baselineY 文本基线 Y 坐标。
 * @param utf8 UTF-8 单行文本；NULL 或空字符串视为无操作返回 true。
 * @param color ARGB32 文本颜色。
 * @return 绘制成功返回 true；未绑定设备返回 false。
 */
bool XPainter_drawText(XPainter* self, int x, int baselineY,
                       const char* utf8, uint32_t color);
/**
 * @brief      计算一行点阵文本的宽度（像素，含 XFont 字号缩放）。
 * @param font 点阵字体（XFont_setFamily 选字库）；NULL 用默认字库。
 * @param utf8 UTF-8 文本；NULL 返回 0。
 * @return 首行宽度（遇 '\n' 停止；等宽字体下 = 字形数 x 字宽 x scale）。
 */
int XPainter_textWidth(const XFont* font, const char* utf8);
/**
 * @brief      字体引擎的「最大单字步进」（整像素；对标
 *             QFontMetrics::maxWidth()）。
 * @details    Qt 链：`QHeaderView::minimumSectionSize()` 等消费者用的是
 *             `fontMetrics().maxWidth()` = `qRound(engine->maxCharWidth())`
 *             （qfontmetrics.cpp:366-371），FT 引擎的 maxCharWidth 就是
 *             `face->size->metrics.max_advance`（qfontengine_ft.cpp:
 *             2269-2275；来源 hhea.advanceWidthMax，捆绑 FreeType
 *             Library/freetype/src/sfnt/sfobjs.c:1412-1413 与
 *             Library/freetype/src/base/ftobjs.c:3193）。本入口按 XFont 的
 *             **当前字号**取同一条引擎值——字号换算是本模块的职责
 *             （painterTargetPixelSize），故 XCore 的 XFontFt 只收像素
 *             字号（XFontFt_fileMaxAdvance，XFontFt.h 有实测口径）。
 *             **与「逐字符采样」的区别（真实数据）**：捆绑缺省字体
 *             XFontOutlineCommon（Noto Sans CJK SC，upem=1000）的
 *             hhea.advanceWidthMax=3000（3em，无任何 Unicode 码点映射到
 *             该字形）⇒ 12pt(16px) 下引擎真值 = 48px，而 ASCII/CJK 字符
 *             采样最多只能取到 1em=16px（旧 xhv_fontMaxWidth 口径）。
 *             这就是 QFontMetrics::maxWidth 不能靠扫字实现的原因。
 * @param font 字体属性对象（家族/字号/字重）；NULL 用默认字库。
 * @return     最大单字步进（像素，四舍五入）；FT 家族槽不可用时：点阵
 *             face 返回字库单元格宽、其余轮廓 face 返回代表字形采样最大
 *             步进；无字库（无 face）返回 0。
 */
int XPainter_maxCharAdvance(const XFont* font);
/**
 * @brief      返回文本基线到字形可视顶部的距离（含 XFont 字号缩放）。
 * @details    对 outline 字体取字形描述的 box_h+ofs_y（与绘制路径的
 *             字形定位公式一致，不含行距）；点阵字体回退为 ascent。
 *             用于光标等需要与字形视觉顶部精确对齐的场景。
 * @param font 点阵字体（XFont_setFamily 选字库）；NULL 用默认字库。
 * @return     基线到字形可视顶部的像素距离。
 */
int XPainter_textGlyphAscent(const XFont* font);
/** @brief 返回指定点阵字体的行高（含 XFont 字号缩放）。 */
int XPainter_textHeight(const XFont* font);
/** @brief 返回指定点阵字体的基线以上高度（含缩放）。 */
int XPainter_textAscent(const XFont* font);
/** @brief 返回指定点阵字体的基线以下高度（含缩放）。 */
int XPainter_textDescent(const XFont* font);

/* ========== 字体点尺寸 → 像素字号（唯一换算点，对标 Qt 逻辑 DPI 语义） ========== */

/**
 * @brief      按目标屏幕把字体点尺寸换算为像素字号（对标 Qt 的
 *             QFont pointSize→pixelSize 走 QScreen logicalDpi 语义）。
 * @details    全框架唯一的 pt→px 换算入口（此前 XPainter.c 与
 *             XTextEdit.c 各持一份写死 96/72 的拷贝）：px =
 *             (int)(pt × scaleDpi / 72 + 0.5)，其中
 *             scaleDpi = (屏幕 dpr > 1 ? 逻辑DPI : 96)（F3 桌面守卫：
 *             dpr<=1 的屏恒取 96，无视 logicalDpi 上报值——posix
 *             Xft.dpi=120/144、win32 LOGPIXELS 环境逐位保持现行为）。
 *             物理放大不在度量层发生：安卓 dpr>1 时 logicalDpi 定版
 *             保持 96，几何放大由平台 present 层承担（设计 §0）。
 *             screen 为 NULL 取主屏；无主屏或 DPI 非法值兜底 96。
 * @param      screen 目标屏幕；NULL 取进程主屏幕。
 * @param      pointSize 字体点尺寸；<=0 返回 0。
 * @return     换算后的像素字号（四舍五入，正数域 +0.5 截断）。
 */
int XPainter_fontPixelSizeForScreen(const XScreen* screen, double pointSize);
/**
 * @brief      按主屏幕把字体点尺寸换算为像素字号（便捷重载）。
 * @details    等价 XPainter_fontPixelSizeForScreen(NULL, pointSize)：
 *             screen 缺省取主屏，再无屏/非法值兜底 96（含 F3 桌面守卫）。
 * @param      pointSize 字体点尺寸；<=0 返回 0。
 * @return     换算后的像素字号。
 */
int XPainter_fontPixelSize(double pointSize);
/**
 * @brief      清空字体度量表记忆全部槽位（DPI/dpr 变化消费者的第一站）。
 * @details    g_fontTableMemos 的键不含 DPI：屏幕 dpr/逻辑 DPI 变化后
 *             必须先失效记忆、再触发全窗口重绘，否则 pt→px 口径已变而
 *             度量表仍命中旧键（对标 Qt QFontCache 在 logicalDpi 变化
 *             时清引擎缓存）。消费顺序契约：先本函数清表，后逐窗口
 *             XWindow_requestUpdate；单线程绘制，无需加锁。
 * @return     无。
 */
void XPainter_fontTableMemosInvalidate(void);

/**
 * @brief      计算文本在给定矩形内按对齐标志的实际包围矩形
 *             （对标 QPainter::boundingRect(rect, flags, text)）。
 * @param      self 绘制器指针（取当前字体）。
 * @param      rect 参考矩形（可为 NULL）。
 * @param      flags 对齐标志（XPAINTER_TEXT_ALIGN_* 位组合；0=左对齐）。
 * @param      utf8 UTF-8 文本；NULL 视为空文本。
 * @param      out 输出矩形（可为 NULL）。
 * @return     无返回值。
 */
void XPainter_boundingRect(XPainter* self, const XRect* rect, int flags,
                           const char* utf8, XRect* out);

/**
 * @brief      绘制一个 UTF-8 码点字形并返回消耗字节数。
 * @details    供 XLabel 逐字形着色（选中段/链接段）与链接下划线使用：
 *             - 从 utf8 解码下一个码点，按字体像素字号整倍缩放输出字形，
 *               随后通过 XPainter_fillRect 逐运行段绘制；
 *             - 控制字符占一个字宽但不绘制字形；
 *             - 未绑定设备时不做绘制，但仍返回本次解码消耗的字节数。
 * @param self  绘制器指针。
 * @param x     缩放后字形左上角 X。
 * @param baselineY 缩放后基线 Y。
 * @param utf8  指向待绘制码点的 UTF-8 指针；NULL 或 NUL 返回 0。
 * @param color ARGB32 字形颜色。
 * @return 已消耗的字节数（1~4）；NUL/输入空返回 0。
 */
int XPainter_drawGlyph(XPainter* self, int x, int baselineY,
                       const char* utf8, uint32_t color);

/**
 * @brief      计算 UTF-8 文本指定字节区间 [startByte, endByte) 的宽度。
 * @details    供 XLabel 逐行断行/测宽使用；区间必须落在完整码点边界上，
 *             内部按字节边界解码，不会越界读取。
 * @param font      点阵字体（XFont_setFamily 选字库）；NULL 用默认字库。
 * @param utf8      UTF-8 文本；NULL 返回 0。
 * @param startByte 起始字节偏移（不含负值）。
 * @param endByte   结束字节偏移（排他）；大于文本长度时按文本长度处理。
 * @return 区间内字形数 x 字宽 x scale。
 */
int XPainter_textWidthRange(const XFont* font, const char* utf8,
                            int startByte, int endByte);

/* ========== 当前字体（对标 QPainter::setFont/font） ========== */

/**
 * @brief      设置绘制文本时使用的字体（对标 QPainter::setFont）；未激活时忽略。
 * @details    drawText/drawGlyph 使用绘制器当前字体；字体家族选择内置
 *             XFont 字库、像素字号决定整倍缩放（XFont_setFamily 等）。
 * @param self 绘制器指针。
 * @param font 要使用的 XFont；NULL 恢复为内置默认字库（8x16、1 倍）。
 */
void XPainter_setFont(XPainter* self, const XFont* font);

/**
 * @brief      获取绘制文本时使用的当前字体（对标 QPainter::font）。
 * @param self 绘制器指针。
 * @return 当前字体指针；self 为 NULL 时返回 NULL。
 */
const XFont* XPainter_font(const XPainter* self);

/**
 * @brief      保存当前绘制状态到状态栈。
 * @param self 绘制器指针。
 * @return 保存成功返回 true；未绑定设备或内部扩容失败返回 false。
 */
bool XPainter_save(XPainter* self);

/**
 * @brief      从状态栈恢复最近一次保存的绘制状态。
 * @param self 绘制器指针。
 * @return 恢复成功返回 true；未绑定设备或栈为空返回 false。
 */
bool XPainter_restore(XPainter* self);

/* ========== 画笔 / 画刷 ========== */

/**
 * @brief      设置画笔颜色（对标 QPainter::setPen，颜色版）；未激活时忽略。
 * @param self 绘制器指针。
 * @param color ARGB32 颜色。
 * @note       与 Qt 的 QColor 重载一致，同时恢复 1 像素实线、SquareCap
 *             和 BevelJoin；需要其他样式时应在此调用后再设置。
 */
void XPainter_setPen(XPainter* self, uint32_t color);
#if XPAINTER_PENSTYLE_ON
/**
 * @brief 设置画笔样式重载（对标 QPainter::setPen(Qt::PenStyle）。
 * @details 设置为指定样式、黑色、1 像素宽、SquareCap 和 BevelJoin；
 *          NoPen 会关闭线段绘制。
 * @param self 绘制器指针；未激活时忽略。
 * @param style 画笔样式。
 */
void XPainter_setPen_2(XPainter* self, XPainterPenStyle style);
#endif /* XPAINTER_PENSTYLE_ON */
/**
 * @brief      获取当前画笔颜色。
 * @param self 绘制器指针。
 * @return ARGB32 颜色。
 */
uint32_t XPainter_penColor(const XPainter* self);
/**
 * @brief      设置画笔宽度（对标 QPen::setWidth）；未激活时忽略。
 * @details    宽度 0 表示 cosmetic pen，绘制时保持一像素宽且不随变换
 *             缩放；负值或大于等于 32768 的值超出 Qt 范围，调用被忽略。
 * @param self 绘制器指针。
 * @param width 画笔宽度。
 */
void XPainter_setPenWidth(XPainter* self, int width);
/**
 * @brief      获取当前画笔宽度。
 * @param self 绘制器指针。
 * @return 画笔宽度（像素）。
 */
int XPainter_penWidth(const XPainter* self);
/**
 * @brief      设置画刷颜色（fillRect_2 使用）；未激活时忽略。
 * @param self 绘制器指针。
 * @param color ARGB32 颜色。
 */
void XPainter_setBrush(XPainter* self, uint32_t color);
#if XPAINTER_BRUSH_ON
/**
 * @brief 设置画刷样式重载（对标 QPainter::setBrush(Qt::BrushStyle)）。
 * @details 样式版使用黑色画刷；NoBrush 关闭填充，渐变样式清空旧渐变参数。
 * @param self 绘制器指针；未激活时忽略。
 * @param style 画刷样式。
 */
void XPainter_setBrush_2(XPainter* self, XPainterBrushStyle style);
#endif /* XPAINTER_BRUSH_ON */
/**
 * @brief      获取当前画刷颜色。
 * @param self 绘制器指针。
 * @return ARGB32 颜色。
 */
uint32_t XPainter_brushColor(const XPainter* self);

/**
 * @brief      设置背景颜色（对标 QPainter::setBackground）；未激活时忽略。
 * @param self 绘制器指针。
 * @param color ARGB32 背景颜色，默认不透明白。
 */
void XPainter_setBackground(XPainter* self, uint32_t color);

/**
 * @brief      获取当前背景颜色（对标 QPainter::background 的颜色部分）。
 * @param self 绘制器指针。
 * @return 活动绘制器的背景画刷颜色；未激活时返回 Qt 虚拟默认画刷的黑色，
 *         self 为 NULL 返回 0。
 */
uint32_t XPainter_background(const XPainter* self);

#if XPAINTER_BACKGROUND_ON
#if XPAINTER_BRUSH_ON
/**
 * @brief 设置完整背景画刷（对标 QPainter::setBackground(const QBrush&)）。
 * @param self 绘制器指针；未激活时忽略。
 * @param brush 背景画刷；NULL 时不修改状态。
 * @note 画刷的样式、颜色和渐变参数会随 save()/restore() 保存；Opaque
 *       文本背景当前按画刷颜色填充，渐变背景在嵌入式文本路径中退化为
 *       画刷基色，其他绘制命令不会隐式填充背景。
 */
void XPainter_setBackground_2(XPainter* self, const XPainterBrush* brush);

/**
 * @brief 获取完整背景画刷（对标 QPainter::background()）。
 * @param self 绘制器指针；NULL 或未激活时输出 Qt 默认的 NoBrush/黑色。
 * @param out 输出画刷结构体；NULL 时忽略。
 */
void XPainter_backgroundBrush(const XPainter* self, XPainterBrush* out);
#endif /* XPAINTER_BRUSH_ON */

/**
 * @brief 设置背景填充模式（对标 QPainter::setBackgroundMode）。
 * @param self 绘制器指针；未激活时忽略。
 * @param mode Transparent 或 Opaque；非法值保持原状态。
 */
void XPainter_setBackgroundMode(XPainter* self, XPainterBackgroundMode mode);

/**
 * @brief 获取当前背景填充模式（对标 QPainter::backgroundMode）。
 * @param self 绘制器指针；NULL 返回 Transparent。
 * @return 当前背景模式。
 */
XPainterBackgroundMode XPainter_backgroundMode(const XPainter* self);
#endif /* XPAINTER_BACKGROUND_ON */

#if XPAINTER_PENSTYLE_ON
/* ========== 画笔样式（对标 QPen Style/CapStyle/JoinStyle） ========== */

/** @brief 设置画笔线段样式（对标 QPen::setStyle）；未激活时忽略。 */
void XPainter_setPenStyle(XPainter* self, XPainterPenStyle style);
/** @brief 获取当前画笔线段样式。 */
XPainterPenStyle XPainter_penStyle(const XPainter* self);
/** @brief 设置画笔端点样式（对标 QPen::setCapStyle）；未激活时忽略。 */
void XPainter_setPenCapStyle(XPainter* self, XPainterPenCapStyle cap);
/** @brief 获取当前画笔端点样式。 */
XPainterPenCapStyle XPainter_penCapStyle(const XPainter* self);
/** @brief 设置画笔拐角样式（对标 QPen::setJoinStyle）；未激活时忽略。 */
void XPainter_setPenJoinStyle(XPainter* self, XPainterPenJoinStyle join);
/** @brief 获取当前画笔拐角样式。 */
XPainterPenJoinStyle XPainter_penJoinStyle(const XPainter* self);
/**
 * @brief 设置 MiterJoin 斜接上限（对标 QPen::setMiterLimit）。
 * @param self 绘制器指针；未激活时忽略。
 * @param limit miter 长度与笔宽之比阈值；小于 1 的值钳位为 1（Qt 存储
 *              不钳位，但阈值 ≤1 时两方均恒回退 Bevel、行为一致）。
 *              默认 2。
 */
void XPainter_setMiterLimit(XPainter* self, float limit);
/** @brief 获取 MiterJoin 斜接上限（对标 QPen::miterLimit；NULL 返回 2）。 */
float XPainter_miterLimit(const XPainter* self);
/** @brief 设置用户自定义虚线节距（对标 QPen::setDashPattern）。
 * @param self 绘制器指针。
 * @param pattern 画/空交替节距数组，单位为笔宽倍数（对标 QPen::
 *                dashPattern 口径：数值均以笔宽为单位，绘制时按
 *                qt_scale_dash_pattern 乘以笔宽缩放，并非像素）；
 *                可为 NULL 表示清除自定义节距。
 * @param count 节距数量（最多 16；0 或负数表示清除）。
 * @return 无返回值；未激活或参数非法时忽略。
 * @note  与 Qt 的差异：QPen::setDashPattern 会自动把画笔样式置为
 *        CustomDashLine，XGui 需另行显式调用 XPainter_setPenStyle(
 *        XPainterPenStyle_CustomDashLine)，否则自定义节距不生效。
 */
void XPainter_setDashPattern(XPainter* self, const float* pattern,
                             int count);
/** @brief 查询用户自定义虚线节距（对标 QPen::dashPattern）。
 * @param self 绘制器指针。
 * @param out 输出缓冲区（至少 16 个 float）；可为 NULL 仅查询数量。
 * @param capacity 输出缓冲区容量。
 * @return 实际节距数量；未设置返回 0。
 */
int XPainter_dashPattern(const XPainter* self, float* out, int capacity);
#endif /* XPAINTER_PENSTYLE_ON */

#if XPAINTER_BRUSH_ON
/* ========== 画刷样式与渐变色（对标 QBrush/QGradient） ========== */

/**
 * @brief 设置画刷样式（对标 QBrush::setStyle）；未激活或非法样式时忽略。
 * @param self 绘制器指针。
 * @param style 画刷样式；数值与 Qt::BrushStyle 一致。
 * @note Dense/Hor/Ver/Diag 图案在软件后端按当前纯色近似；TexturePattern
 *       需要独立图像资源，当前接口不接受该样式并保持原画刷不变。渐变样式
 *       使用 XPainter_setBrushGradient 提供的渐变参数。
 */
void XPainter_setBrushStyle(XPainter* self, XPainterBrushStyle style);
/** @brief 获取当前画刷样式。 */
XPainterBrushStyle XPainter_brushStyle(const XPainter* self);
/**
 * @brief 设置渐变色画刷（对标 QBrush(QGradient)）；未激活时忽略。
 * @param self 绘制器指针。
 * @param gradient 渐变色描述；NULL 恢复纯色画刷。
 */
void XPainter_setBrushGradient(XPainter* self,
                               const XPainterGradient* gradient);
/** @brief 获取当前画刷完整描述（含样式/颜色/渐变色）。 */
void XPainter_brush(const XPainter* self, XPainterBrush* out);
/** @brief 初始化一个线性渐变色描述。 */
void XPainterGradient_initLinear(XPainterGradient* gradient,
                                 float x1, float y1, float x2, float y2);
/** @brief 初始化一个径向渐变色描述。 */
void XPainterGradient_initRadial(XPainterGradient* gradient,
                                 float cx, float cy, float radius,
                                 float focalX, float focalY);
/** @brief 初始化一个锥形渐变色描述。 */
void XPainterGradient_initConical(XPainterGradient* gradient,
                                  float cx, float cy, float angleDeg);
/** @brief 设置一个渐变色停止点（按位置排序；同位置覆盖；越界忽略）。 */
void XPainterGradient_addStop(XPainterGradient* gradient,
                              float position, uint32_t color);
#endif /* XPAINTER_BRUSH_ON */

#if XPAINTER_BRUSH_ORIGIN_ON
/**
 * @brief 设置画刷原点（对标 QPainter::setBrushOrigin）。
 * @details 原点定义画刷坐标系的 (0,0)，渐变和嵌入式画刷采样均会使用该
 *          偏移；绘制器未激活时调用被忽略。浮点参数同时覆盖 Qt 的
 *          QPointF 重载，传入整数即可获得 QPoint/int 重载效果。
 * @param self 绘制器指针。
 * @param x 画刷原点 X 坐标。
 * @param y 画刷原点 Y 坐标。
 */
void XPainter_setBrushOrigin(XPainter* self, float x, float y);
/**
 * @brief 获取画刷原点（对标 QPainter::brushOrigin，按值返回）。
 * @param self 绘制器指针；未激活或为空时返回 (0,0)。
 * @return 整型画刷原点；按 Qt QPointF::toPoint() 规则四舍五入。
 * @note [按值返回 2026-11-25] 原 `void(self, XPoint* out)` 出参入口已删除。
 */
XPoint XPainter_brushOrigin(const XPainter* self);
#endif /* XPAINTER_BRUSH_ORIGIN_ON */

/* ========== 裁剪 ========== */

#if XPAINTER_CLIP_ON
/**
 * @brief      以指定操作设置逻辑坐标裁剪矩形（对标 QPainter::setClipRect）。
 * @param self 绘制器指针。
 * @param rect 逻辑坐标裁剪矩形；NULL 时不修改状态，空矩形表示裁剪为空。
 * @param operation 裁剪操作；ReplaceClip 替换，IntersectClip 与当前有效裁剪
 *                  取交集，NoClip 关闭裁剪。当前未启用裁剪时，IntersectClip
 *                  按 Qt 光栅引擎行为退化为 ReplaceClip。
 */
void XPainter_setClipRect(XPainter* self, const XRect* rect,
                          XPainterClipOperation operation);
/**
 * @brief      设置/清除表面裁剪（对标 Qt 绘制引擎 systemClip）。
 * @details    由 paintTree 在派发 paintEvent 前按脏区调用：此后在该
 *             设备上创建的所有 painter 自动继承该裁剪，且 putPixel/
 *             fillRect/blit 的独立判定使 setClipRect(Replace) 也无法
 *             把像素写到表面裁剪之外。
 * @param rect 表面像素坐标裁剪矩形；NULL 或空矩形清除。
 */
void XPainter_setSurfaceClipRect(const XRect* rect, XImage* target);
void XPainter_clearSurfaceClipRect(void);
/* 当前表面裁剪查询（未启用返回 NULL/NULL）：供离屏渲染段保存/恢复
 * 外层裁剪现场使用（效果快照等控件本地坐标渲染必须脱离设备坐标
 * 裁剪，见 xwidget_drawWithGraphicsEffect）。 */
const XRect* XPainter_surfaceClipRect(void);
XImage* XPainter_surfaceClipTarget(void);
/**
 * @brief      判断是否启用了裁剪。
 * @param self 绘制器指针。
 * @return 启用裁剪返回 true。
 */
bool XPainter_hasClipping(const XPainter* self);

/**
 * @brief      启用/禁用裁剪而不清空裁剪矩形（对标 QPainter::setClipping）。
 * @param self 绘制器指针。
 * @param enable true 时启用（需已有有效裁剪矩形），false 时关闭。
 */
void XPainter_setClipping(XPainter* self, bool enable);

/**
 * @brief      获取当前裁剪边界矩形（对标 QPainter::clipBoundingRect，
 *             按值返回）。
 * @details    有已设置的裁剪记录时返回该矩形（含 setClipping(false)
 *             或 NoClip 关闭后仍保留的场景）；空矩形保留其坐标并返回零宽高，
 *             未设置过时返回零矩形。
 * @param self 绘制器指针。
 * @return 裁剪边界矩形（逻辑坐标）。
 * @note [按值返回 2026-11-25] 原 `void(self, XRect* out)` 出参入口已删除；
 *       「未设置/变换不可逆 ⇒ 零矩形」口径不变。
 */
XRect XPainter_clipBoundingRect(const XPainter* self);

#if XPAINTER_CLIP_REGION_ON
/**
 * @brief 设置区域裁剪（对标 QPainter::setClipRegion）。
 * @param self 绘制器指针。
 * @param region 逻辑坐标区域；NULL 视为空操作，不改变当前状态。
 * @param operation 裁剪操作；非法值按 ReplaceClip 处理。
 * @note 区域中的整数矩形按当前组合变换映射到设备坐标；关闭
 *       XPAINTER_CLIP_REGION_ON 后该接口不会暴露，适合极小固件。
 */
void XPainter_setClipRegion(XPainter* self, const XRegion* region,
                            XPainterClipOperation operation);

/**
 * @brief 获取当前区域裁剪（对标 QPainter::clipRegion）。
 * @param self 绘制器指针；未激活时输出空区域。
 * @param out 输出区域；调用方负责在使用后调用 XRegion_deinit。
 * @note 输出使用当前逻辑坐标；非恒等变换下按逆变换后的整数包围矩形
 *       表示，与 QPainter 对复杂浮点区域的离散化规则一致。
 */
void XPainter_clipRegion(const XPainter* self, XRegion* out);
#endif /* XPAINTER_CLIP_REGION_ON */

#if XPAINTER_PATH_ON
/**
 * @brief 设置路径裁剪（对标 QPainter::setClipPath）。
 * @details 路径按设置时的有效变换光栅化为设备空间覆盖掩码，绘制与
 *          既有 clipRect/clipRegion/表面裁剪做与运算（对标 Qt raster
 *          引擎的位图裁剪）；clipPath() 返回所设路径（逻辑坐标）。
 *          路径为轴对齐矩形子路径时按矩形快路径语义直接走既有
 *          clipRect 管线（掩码零开销）。Picture 指令集无路径裁剪
 *          操作码，录制退化为路径包围盒的 setClipRect（与 Qt
 *          QPicture 对区域裁剪的离散化口径一致的近似）。
 * @param self 绘制器指针。
 * @param path 逻辑坐标路径；NULL 视为空操作。
 * @param operation 裁剪操作；非法值按 ReplaceClip 处理。IntersectClip
 *                  与既有裁剪相交；当既有裁剪已含路径时，路径对路径
 *                  的精确交集暂以两者包围盒近似（登记偏差）。
 * @return 无返回值。
 */
void XPainter_setClipPath(XPainter* self, const XPainterPath* path,
                          XPainterClipOperation operation);
/**
 * @brief 获取当前路径裁剪（对标 QPainter::clipPath）。
 * @details 返回最近一次 setClipPath 设置路径的深拷贝（逻辑坐标，
 *          含 fillRule），与 Qt 返回所设路径本身一致。
 * @param self 绘制器指针；可为 NULL。
 * @param out 输出路径；调用方负责 XPainterPath_deinit。
 * @return 无返回值。
 */
void XPainter_clipPath(const XPainter* self, XPainterPath* out);
#endif /* XPAINTER_PATH_ON */
#endif /* XPAINTER_CLIP_ON */

/* ========== 变换 ========== */

/**
 * @brief      设置用户坐标到设备坐标的变换矩阵。
 * @param self 绘制器指针。
 * @param matrix 变换矩阵；NULL 时不修改状态。
 * @param combine true 时与当前矩阵组合，false 时直接替换（对标
 *                QPainter::setTransform 的 combine 参数）。
 */
void XPainter_setTransform(XPainter* self, const XImageTransform* matrix,
                           bool combine);
/**
 * @brief      获取当前变换矩阵。
 * @param self 绘制器指针。
 * @param out 输出矩阵；可为 NULL。
 */
void XPainter_transform(const XPainter* self, XImageTransform* out);
/**
 * @brief      重置变换为单位矩阵。
 * @param self 绘制器指针。
 */
void XPainter_resetTransform(XPainter* self);
/**
 * @brief      叠加平移变换（对标 QPainter::translate）。
 * @param self 绘制器指针。
 * @param dx X 方向平移量。
 * @param dy Y 方向平移量。
 */
void XPainter_translate(XPainter* self, float dx, float dy);
/**
 * @brief      叠加缩放变换（对标 QPainter::scale）。
 * @param self 绘制器指针。
 * @param sx X 方向缩放系数。
 * @param sy Y 方向缩放系数。
 */
void XPainter_scale(XPainter* self, float sx, float sy);
/**
 * @brief      叠加旋转变换（对标 QPainter::rotate，角度制，顺时针为正）。
 * @param self 绘制器指针。
 * @param degrees 旋转角度。
 */
void XPainter_rotate(XPainter* self, float degrees);

/**
 * @brief      叠加切变变换（对标 QPainter::shear）。
 * @param self 绘制器指针。
 * @param sh 水平剪切系数。
 * @param sv 垂直剪切系数。
 */
void XPainter_shear(XPainter* self, float sh, float sv);
/**
 * @brief      设置世界变换（对标 QPainter::setWorldTransform）。
 * @param self 绘制器指针。
 * @param matrix 变换矩阵；NULL 时不修改状态。
 * @param combine true 时与当前世界矩阵组合，false 时直接替换。
 */
void XPainter_setWorldTransform(XPainter* self, const XImageTransform* matrix,
                                bool combine);
/**
 * @brief      获取当前世界变换（对标 QPainter::worldTransform）。
 * @param self 绘制器指针。
 * @param out 输出矩阵；可为 NULL。
 */
void XPainter_worldTransform(const XPainter* self, XImageTransform* out);
#if XPAINTER_WORLD_MATRIX_ON
/**
 * @brief 启用或停用世界变换（对标 QPainter::setWorldMatrixEnabled）。
 * @details 停用时保留 m_transform 的数值，但后续绘制按单位变换执行；绘制器
 *          未绑定设备时不修改状态。
 * @param self 绘制器指针。
 * @param enabled true 应用世界变换，false 暂时忽略世界变换。
 */
void XPainter_setWorldMatrixEnabled(XPainter* self, bool enabled);
/**
 * @brief 查询世界变换是否应用于绘制（对标 QPainter::worldMatrixEnabled）。
 * @param self 绘制器指针。
 * @return 已绑定设备且世界变换启用时返回 true，否则返回 false。
 */
bool XPainter_worldMatrixEnabled(const XPainter* self);
#endif /* XPAINTER_WORLD_MATRIX_ON */
/**
 * @brief      获取世界变换与 window/viewport 视图变换的组合矩阵。
 * @details    对标 QPainter::combinedTransform。该查询始终使用已保存的世界
 *             矩阵数值；世界矩阵开关只决定实际绘制是否应用该矩阵。未激活
 *             绘制器、退化窗口或空指针时输出单位矩阵。
 * @param self 绘制器指针。
 * @param out 输出组合矩阵；可为 NULL。
 */
void XPainter_combinedTransform(const XPainter* self, XImageTransform* out);
/**
 * @brief 获取逻辑坐标到设备坐标的变换矩阵（对标 QPainter::deviceTransform）。
 * @details 对内置 XImage/XPicture 后端，设备原点没有额外偏移，因此结果与
 *          XPainter_combinedTransform 相同；未激活时输出单位矩阵。
 * @param self 绘制器指针。
 * @param out 输出设备变换矩阵；可为 NULL。
 */
void XPainter_deviceTransform(const XPainter* self, XImageTransform* out);
#if XPAINTER_VIEW_TRANSFORM_ON
/**
 * @brief      设置逻辑窗口矩形并启用视图变换（对标 QPainter::setWindow）。
 * @details    window 表示逻辑坐标系，viewport 表示设备坐标系。调用后保留
 *             viewport 原值并立即启用映射；矩形宽或高为 0 时状态仍被保存，
 *             但软件后端无法构造可用缩放矩阵，后续绘制返回失败。
 * @param self 绘制器指针。
 * @param window 逻辑窗口矩形；NULL 时不修改状态。
 */
void XPainter_setWindow(XPainter* self, const XRect* window);
/**
 * @brief      获取逻辑窗口矩形（对标 QPainter::window，按值返回）。
 * @param self 绘制器指针；未激活绘制器返回零矩形。
 * @return 逻辑窗口矩形。
 * @note [按值返回 2026-11-25] 原 `void(self, XRect* out)` 出参入口已删除。
 */
XRect XPainter_window(const XPainter* self);
/**
 * @brief      设置设备视口矩形并启用视图变换（对标 QPainter::setViewport）。
 * @details    viewport 表示设备坐标系，window 表示逻辑坐标系。调用后保留
 *             window 原值并立即启用映射。
 * @param self 绘制器指针。
 * @param viewport 设备视口矩形；NULL 时不修改状态。
 */
void XPainter_setViewport(XPainter* self, const XRect* viewport);
/**
 * @brief      获取设备视口矩形（对标 QPainter::viewport，按值返回）。
 * @param self 绘制器指针；未激活绘制器返回零矩形。
 * @return 设备视口矩形。
 * @note [按值返回 2026-11-25] 原 `void(self, XRect* out)` 出参入口已删除。
 */
XRect XPainter_viewport(const XPainter* self);
/**
 * @brief      启用或停用 window/viewport 视图变换。
 * @details    对标 QPainter::setViewTransformEnabled。停用时保留 window 和
 *             viewport 数值，实际绘制只使用世界变换。
 * @param self 绘制器指针。
 * @param enabled true 应用视图变换，false 暂时忽略视图变换。
 */
void XPainter_setViewTransformEnabled(XPainter* self, bool enabled);
/**
 * @brief      查询视图变换是否应用于绘制（对标 QPainter::viewTransformEnabled）。
 * @param self 绘制器指针。
 * @return 已绑定设备且视图变换启用时返回 true，否则返回 false。
 */
bool XPainter_viewTransformEnabled(const XPainter* self);
/**
 * @brief      把逻辑窗口坐标点正向映射为设备视口坐标点（本绘制器状态）。
 * @details    统一坐标变换的正向入口：与 painterViewTransform 消费同一
 *             m_window/m_viewport/m_viewTransformEnabled 状态和同一比例
 *             公式，保证渲染缩放与点级映射同源同参数。视图变换停用时
 *             为恒等映射（返回等于输入）。结果按就近取整。
 * @param self 绘制器指针。
 * @param pos 逻辑坐标输入点；NULL 时返回 (0,0)。
 * @return 设备坐标点；**任何退化/失败路径返回恒等（等于输入）**，故调用方
 *         可无条件使用返回值。
 * @note [按值返回 2026-11-25] 原 `bool(self, pos, XPoint* out)` 出参入口已
 *       删除（不保留包装）：原 bool 只表示「是否真的应用了变换」，输出在
 *       失败路径本就等于输入（恒等契约），故不再作为返回值暴露；需要判断
 *       变换是否生效请查 XPainter_viewTransformEnabled(self)。
 */
XPoint XPainter_mapWindowToViewport(XPainter* self, const XPoint* pos);
/**
 * @brief      把设备视口坐标点逆映射为逻辑窗口坐标点（本绘制器状态）。
 * @details    统一坐标变换的逆向入口，是 XPainter_mapWindowToViewport
 *             的互逆函数：与正向共享同一状态与比例公式，先正后逆在
 *             取整误差内还原输入点。视图变换停用时为恒等映射。结果按
 *             就近取整。
 * @param self 绘制器指针。
 * @param pos 设备坐标输入点；NULL 时返回 (0,0)。
 * @return 逻辑坐标点；**任何退化/失败路径返回恒等（等于输入）**。
 * @note [按值返回 2026-11-25] 原 `bool(self, pos, XPoint* out)` 出参入口已
 *       删除；原 bool 语义同正向说明（XPainter_mapWindowToViewport 头注）。
 */
XPoint XPainter_mapViewportToWindow(XPainter* self, const XPoint* pos);
/**
 * @brief      设置应用级 window/viewport 视图状态（统一坐标变换单一存储）。
 * @details    类级静态状态，供"逻辑画布→任意客户区"整窗映射使用：输入
 *             侧 XPainter_mapViewportToWindow_static 与渲染侧
 *             XPainter_setWindow/XPainter_setViewport（painterViewTransform
 *             消费）都应以本状态同参数喂入，实现两链同源。窗口与视口
 *             宽高均为正时映射激活，否则视为未激活（映射恒等）。应用级
 *             单映射：多顶层窗口各自逻辑画布的场景由激活方负责逐窗口
 *             切换。必须在 WM_SIZE 同步链内（XWidget_applyWindowGeometry）
 *             通过 XPainter_refreshViewTransformViewportSize_static 同步
 *             刷新视口尺寸，禁止推迟到 PAINT flush。
 * @param      window 逻辑窗口矩形；NULL 时不修改状态。
 * @param      viewport 设备视口矩形；NULL 时不修改状态。
 * @return     无。参数非法时保持原状态不变。
 */
void XPainter_setViewTransform_static(const XRect* window,
                                      const XRect* viewport);
/**
 * @brief      复位应用级 window/viewport 视图状态为零矩形（未激活）。
 * @details    与 XPainter_setViewTransform_static 配对；复位后全部
 *             _static 映射恒等（输出等于输入并返回 false），输入命中与
 *             渲染回到 1:1 客户坐标口径。
 * @return     无。
 */
void XPainter_resetViewTransform_static(void);
/**
 * @brief      刷新应用级视图状态的设备视口宽高（resize 同步链专用）。
 * @details    仅改视口宽度高度（原点与逻辑窗口保持不变）；未激活时
 *             即时短路，零行为差异。唯一约定调用点是
 *             XWidget_applyWindowGeometry——必须在 MOVE/RESIZE 事件派发
 *             之前执行，保证命中几何与渲染比例同帧同值，避免一帧
 *             "旧比例命中、新比例渲染"的两源窗口。
 * @param      width 新视口宽度（像素）。
 * @param      height 新视口高度（像素）。
 * @return     无。
 */
void XPainter_refreshViewTransformViewportSize_static(int width, int height);
/**
 * @brief      把逻辑窗口坐标点正向映射为设备视口坐标点（应用级状态，
 *             按值返回）。
 * @details    读取 XPainter_setViewTransform_static 设置的类级状态，
 *             比例公式与渲染正变换/绘制器级映射同源。未激活时为恒等
 *             映射（返回等于输入）。
 * @param pos 逻辑坐标输入点；NULL 时返回 (0,0)。
 * @return 设备坐标点；**任何退化/失败路径返回恒等（等于输入）**，故调用方
 *         可无条件使用返回值。
 * @note [按值返回 2026-11-25] 原 `bool(pos, XPoint* out)` 出参入口已删除；
 *       原 bool 只表示「是否激活并真的映射」，未激活输出本就等于输入。
 */
XPoint XPainter_mapWindowToViewport_static(const XPoint* pos);
/**
 * @brief      把设备视口坐标点逆映射为逻辑窗口坐标点（应用级状态，
 *             按值返回）。
 * @details    XPainter_mapWindowToViewport_static 的互逆函数；输入链
 *             命中测试（XWidget_dispatchPointerEvent）以本函数把平台
 *             客户坐标还原为逻辑画布坐标，与渲染正变换共用同一比例
 *             状态。未激活时为恒等映射（返回等于输入）。
 * @param pos 设备坐标输入点；NULL 时返回 (0,0)。
 * @return 逻辑坐标点；**任何退化/失败路径返回恒等（等于输入）**，故调用方
 *         可无条件使用返回值。
 * @note [按值返回 2026-11-25] 原 `bool(pos, XPoint* out)` 出参入口已删除；
 *       未激活输出本就等于输入（恒等），原 bool 不再暴露。
 */
XPoint XPainter_mapViewportToWindow_static(const XPoint* pos);
#endif /* XPAINTER_VIEW_TRANSFORM_ON */

/* ========== 透明度与合成 ========== */

/**
 * @brief      设置整体不透明度（0.0~1.0，越界自动钳位）；未激活时忽略。
 * @param self 绘制器指针。
 * @param opacity 不透明度。
 */
void XPainter_setOpacity(XPainter* self, float opacity);
/**
 * @brief      获取当前不透明度。
 * @param self 绘制器指针。
 * @return 不透明度（0.0~1.0）；self 为 NULL 时返回默认值 1.0。
 */
float XPainter_opacity(const XPainter* self);
/**
 * @brief      设置合成模式；未激活或超出 Qt 6.8 枚举范围的值忽略。
 * @param self 绘制器指针。
 * @param mode Qt 6.8 的 24 个 Porter-Duff/SVG 和 14 个 RasterOp 模式值。
 */
void XPainter_setCompositionMode(XPainter* self, XPainterCompositionMode mode);
/**
 * @brief      获取当前合成模式。
 * @param self 绘制器指针。
 * @return 合成模式。
 */
XPainterCompositionMode XPainter_compositionMode(const XPainter* self);

#if XPAINTER_RENDERHINT_ON
/**
 * @brief 设置或清除单个渲染提示（对标 QPainter::setRenderHint）。
 * @param self 绘制器指针。
 * @param hint 渲染提示位。
 * @param enabled true 设置该位，false 清除该位。
 */
void XPainter_setRenderHint(XPainter* self, XPainterRenderHint hint,
                            bool enabled);

/**
 * @brief 按位设置或清除渲染提示集合（对标 QPainter::setRenderHints）。
 * @param self 绘制器指针。
 * @param hints 渲染提示位集合。
 * @param enabled true 设置所有位，false 清除所有位。
 */
void XPainter_setRenderHints(XPainter* self, XPainterRenderHints hints,
                             bool enabled);

/**
 * @brief 获取当前渲染提示集合（对标 QPainter::renderHints）。
 * @param self 绘制器指针。
 * @return 当前渲染提示位集合；self 为空时返回 0。
 */
XPainterRenderHints XPainter_renderHints(const XPainter* self);

/**
 * @brief 判断指定渲染提示是否启用（对标 QPainter::testRenderHint）。
 * @param self 绘制器指针。
 * @param hint 待判断的渲染提示位。
 * @return 指定位全部启用返回 true。
 */
bool XPainter_testRenderHint(const XPainter* self, XPainterRenderHint hint);
#endif /* XPAINTER_RENDERHINT_ON */

#if XPAINTER_LAYOUT_DIRECTION_ON
/**
 * @brief 设置文本布局方向（对标 QPainter::setLayoutDirection）。
 * @details 与 Qt 6.8 一致，绘制器未激活时没有状态对象，调用会被忽略；
 *          空指针调用同样被忽略。激活后设置的方向随 save()/restore()
 *          保存，并在 end() 后恢复为 Auto。
 * @param self 绘制器指针。
 * @param direction 布局方向；非法值按 Auto 处理。
 */
void XPainter_setLayoutDirection(XPainter* self,
                                 XPainterLayoutDirection direction);

/**
 * @brief 获取文本布局方向（对标 QPainter::layoutDirection）。
 * @param self 绘制器指针。
 * @return 当前保存方向；self 为空时返回 Auto。
 */
XPainterLayoutDirection XPainter_layoutDirection(const XPainter* self);
#endif /* XPAINTER_LAYOUT_DIRECTION_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XPAINTER_H */
