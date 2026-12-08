/******************************************************************************
 * @file       XImageIOHandler.h
 * @brief      XImageIOHandler 图像输入输出处理器基类（对标 Qt 6.8 QImageIOHandler）
 * @author     XinYueC 团队
 * @note       提供图像格式插件的抽象基类，子类实现具体格式的读写操作
 ******************************************************************************/
#ifndef XIMAGEIOHANDLER_H
#define XIMAGEIOHANDLER_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XImage.h"
#include "XImageFormat.h"
#include "XClass.h"
#include "XIODevice.h"
#include "XString.h"
#include "XStringList.h"

/**
 * @brief      XImageIOHandler 图像选项枚举（对标 Qt 6.8 QImageIOHandler::ImageOption）
 */
typedef enum XImageIOHandlerOption
{
    XImageIOHandlerOption_Size,                /**< 图像尺寸 */
    XImageIOHandlerOption_ClipRect,            /**< 裁剪矩形 */
    XImageIOHandlerOption_Description,         /**< 图像描述 */
    XImageIOHandlerOption_ScaledClipRect,      /**< 缩放后的裁剪矩形 */
    XImageIOHandlerOption_ScaledSize,          /**< 缩放后的尺寸 */
    XImageIOHandlerOption_CompressionRatio,    /**< 压缩比 */
    XImageIOHandlerOption_Gamma,               /**< Gamma 值 */
    XImageIOHandlerOption_Quality,             /**< 质量 */
    XImageIOHandlerOption_Name,                /**< 名称 */
    XImageIOHandlerOption_SubType,             /**< 子类型 */
    XImageIOHandlerOption_IncrementalReading,  /**< 增量读取 */
    XImageIOHandlerOption_Endianness,          /**< 字节序 */
    XImageIOHandlerOption_Animation,           /**< 动画 */
    XImageIOHandlerOption_BackgroundColor,     /**< 背景色 */
    XImageIOHandlerOption_ImageFormat,         /**< 图像格式 */
    XImageIOHandlerOption_SupportedSubTypes,   /**< 支持的子类型 */
    XImageIOHandlerOption_OptimizedWrite,      /**< 优化写入 */
    XImageIOHandlerOption_ProgressiveScanWrite,/**< 渐进式扫描写入 */
    XImageIOHandlerOption_ImageTransformation  /**< 图像变换 */
} XImageIOHandlerOption;

/**
 * @brief      XImageIOHandler 变换枚举（对标 Qt 6.8 QImageIOHandler::Transformation）
 */
typedef enum XImageIOHandlerTransformation
{
    XImageIOHandlerTransformation_None             = 0,   /**< 无变换 */
    XImageIOHandlerTransformation_Mirror           = 1,   /**< 镜像 */
    XImageIOHandlerTransformation_Flip             = 2,   /**< 翻转 */
    XImageIOHandlerTransformation_Rotate180        = 3,   /**< 旋转 180 度 */
    XImageIOHandlerTransformation_Rotate90         = 4,   /**< 旋转 90 度 */
    XImageIOHandlerTransformation_MirrorAndRotate90 = 5,  /**< 镜像并旋转 90 度 */
    XImageIOHandlerTransformation_FlipAndRotate90  = 6,   /**< 翻转并旋转 90 度 */
    XImageIOHandlerTransformation_Rotate270        = 7    /**< 旋转 270 度 */
} XImageIOHandlerTransformation;

/**
 * @brief 图像处理器选项的可移植 C 值容器。
 * @note option/setOption 的 out/value 参数按选项使用对应成员；未知选项返回 false。
 * @note 内存压缩：format（XImageFormat 0..37）与 transformation
 *      （XImageIOHandlerTransformation 0..7）两个枚举成员收窄为 uint8_t，
 *      与 boolean pack 进 1 字节组；尾部 8B 指针组后置（4B → 1B → 指针）。
 *      结构体 64→56 字节；每个 handler 的 m_options 数组按选项数
 *      （XImageIOHandlerOption_ImageTransformation+1）线性缩减同等字节。
 * @warning size 必须保持为首成员（偏移 0）：@note 里的“out/value 按选项
 *      使用对应成员”在本库有两种写法并存——XImageBuiltinPlugin.c 与
 *      XImageReader 的其余选项按 XImageIOHandlerOptionValue* 整体传递并写
 *      value->size，而 XImageReader_size()（XImageReader.c）与回归测试的
 *      mock 处理器直接把 XSize* 当 out 传入。把 size 挪到偏移 16 会让处理器
 *      写到调用方 XSize 之外（栈越界），且调用方尺寸永远停在 {0,0}。
 */
typedef struct XImageIOHandlerOptionValue
{
    XSize size; /**< 尺寸选项值；首成员，偏移 0（见上方 @warning）。 */
    XRect rect; /**< 矩形选项值。 */
    uint32_t color; /**< ARGB32 颜色选项值。 */
    int integer; /**< 整数选项值。 */
    float real; /**< 浮点选项值。 */
    uint8_t format; /**< 图像格式选项值（XImageFormat）。 */
    uint8_t transformation; /**< 变换选项值（XImageIOHandlerTransformation）。 */
    bool boolean; /**< 布尔选项值。 */
    const XString* string; /**< 由调用方持有的字符串对象，不转移所有权。 */
    XStringList* stringList; /**< 字符串列表选项值；由调用方持有，不转移所有权。 */
} XImageIOHandlerOptionValue;

/* 前向声明 */
typedef struct XImageIOHandlerPrivate XImageIOHandlerPrivate;

/**
 * @brief      XImageIOHandler 图像 IO 处理器类结构体（对标 Qt 6.8 QImageIOHandler）
 * @note       继承自 XClass，作为图像格式插件的抽象基类
 */
typedef struct XImageIOHandler
{
    XClass                     m_class;   /**< 继承的基类成员 */
    XImageIOHandlerPrivate*     m_data;    /**< 私有数据指针 */
}XImageIOHandler;

/**
 * @brief      XImageIOHandler 虚函数表枚举
 */
XCLASS_DEFINE_BEGING(XImageIOHandler)
XCLASS_DEFINE_ENUM(XImageIOHandler, CanRead) = XCLASS_VTABLE_GET_SIZE(XClass),  /**< 能否读取 */
XCLASS_DEFINE_ENUM(XImageIOHandler, Read),                                       /**< 读取图像 */
XCLASS_DEFINE_ENUM(XImageIOHandler, Write),                                      /**< 写入图像 */
XCLASS_DEFINE_ENUM(XImageIOHandler, Option),                                     /**< 获取选项 */
XCLASS_DEFINE_ENUM(XImageIOHandler, SetOption),                                  /**< 设置选项 */
XCLASS_DEFINE_ENUM(XImageIOHandler, SupportsOption),                             /**< 是否支持选项 */
XCLASS_DEFINE_ENUM(XImageIOHandler, JumpToNextImage),                            /**< 跳转到下一帧 */
XCLASS_DEFINE_ENUM(XImageIOHandler, JumpToImage),                                /**< 跳转到指定帧 */
XCLASS_DEFINE_ENUM(XImageIOHandler, LoopCount),                                  /**< 循环次数 */
XCLASS_DEFINE_ENUM(XImageIOHandler, ImageCount),                                 /**< 帧数 */
XCLASS_DEFINE_ENUM(XImageIOHandler, NextImageDelay),                             /**< 下一帧延迟 */
XCLASS_DEFINE_ENUM(XImageIOHandler, CurrentImageNumber),                         /**< 当前帧编号 */
XCLASS_DEFINE_ENUM(XImageIOHandler, CurrentImageRect),                           /**< 当前帧矩形 */
XCLASS_DEFINE_END(XImageIOHandler)

/**
 * @brief      初始化 XImageIOHandler 类的虚函数表
 * @return     指向初始化完成的 XVtable 的指针
 */
XVtable* XImageIOHandler_class_init();

/**
 * @brief      在堆上创建 XImageIOHandler 实例
 * @return     指向新创建的 XImageIOHandler 对象的指针，失败返回 NULL
 */
XImageIOHandler* XImageIOHandler_create_ex(XMemoryType memory);

/**
 * @brief      初始化 XImageIOHandler 实例
 * @param self 待初始化的 XImageIOHandler 对象指针
 */
void XImageIOHandler_init(XImageIOHandler* self);

/**
 * @brief      释放 XImageIOHandler 资源
 * @param self 待释放的 XImageIOHandler 对象指针
 */
/**
 * @brief      虚函数调度：释放
 * @param self 待释放的对象指针
 */
/** @brief 删除堆上的图像处理器。 @param self 待删除的处理器指针。 */

/* ========== 设备管理 ========== */

/**
 * @brief      设置 IO 设备
 * @param self   目标 XImageIOHandler 对象指针
 * @param device XIODevice 指针
 */
void XImageIOHandler_setDevice(XImageIOHandler* self, XIODevice* device);

/**
 * @brief      获取 IO 设备
 * @param self 目标 XImageIOHandler 对象指针
 * @return XIODevice 指针
 */
XIODevice* XImageIOHandler_device(const XImageIOHandler* self);

/**
 * @brief      设置图像格式
 * @param self   目标 XImageIOHandler 对象指针
 * @param format 格式字符串
 */
void XImageIOHandler_setFormat(XImageIOHandler* self, const XString* format);

/**
 * @brief 在常量处理器上下文中设置图像格式。
 * @param self 目标处理器对象指针；其内部格式缓存允许在 const 探测路径更新。
 * @param format 格式字符串；传入 NULL 表示清空格式。
 * @note 对标 Qt 6.8 `QImageIOHandler::setFormat(const QByteArray&) const`，
 *       供 `canRead() const` 在识别成功后回写规范格式名；仅修改处理器内部
 *       可变状态，不改变设备或其它选项。
 */
void XImageIOHandler_setFormat_const(const XImageIOHandler* self, const XString* format);

/**
 * @brief 使用 UTF-8 格式名设置图像格式的兼容重载。
 * @param self 目标处理器对象指针。
 * @param format UTF-8 编码的格式名；可为 NULL。
 */
void XImageIOHandler_setFormat_2(XImageIOHandler* self, const char* format);

/**
 * @brief      获取图像格式
 * @param self 目标 XImageIOHandler 对象指针
 * @return 格式字符串
 */
XString* XImageIOHandler_format(const XImageIOHandler* self);
/**
 * @brief 获取图像格式的内部只读引用。
 * @param self 处理器对象指针。
 * @return 内部 XString 引用；对象无格式时返回 NULL，不得释放。
 */
const XString* XImageIOHandler_format_const(const XImageIOHandler* self);
/**
 * @brief 获取图像格式的 UTF-8 兼容指针。
 * @param self 处理器对象指针。
 * @return UTF-8 格式名指针，由内部缓存持有，不得释放。
 */
const char* XImageIOHandler_format_2(const XImageIOHandler* self);

/* ========== 虚函数（供子类重载） ========== */

/**
 * @brief      虚函数：判断是否可以读取（纯虚）
 * @param self 目标 XImageIOHandler 对象指针
 * @return 可以读取返回 true
 */
bool XImageIOHandler_canRead_base(const XImageIOHandler* self);

/**
 * @brief      虚函数：读取图像到 XImage（纯虚）
 * @param self  目标 XImageIOHandler 对象指针
 * @param image 输出图像指针
 * @return 读取成功返回 true
 */
bool XImageIOHandler_read_base(XImageIOHandler* self, XImage* image);

/**
 * @brief      虚函数：写入图像
 * @param self  目标 XImageIOHandler 对象指针
 * @param image 待写入的图像指针
 * @return 写入成功返回 true
 */
bool XImageIOHandler_write_base(XImageIOHandler* self, const XImage* image);

/**
 * @brief      虚函数：获取图像选项值
 * @param self   目标 XImageIOHandler 对象指针
 * @param option 图像选项枚举
 * @param out    输出值指针
 * @return 获取成功返回 true
 */
bool XImageIOHandler_option_base(const XImageIOHandler* self, XImageIOHandlerOption option, void* out);

/**
 * @brief      虚函数：设置图像选项值
 * @param self   目标 XImageIOHandler 对象指针
 * @param option 图像选项枚举
 * @param value  值指针
 */
void XImageIOHandler_setOption_base(XImageIOHandler* self, XImageIOHandlerOption option, const void* value);

/**
 * @brief      虚函数：判断是否支持指定选项
 * @param self   目标 XImageIOHandler 对象指针
 * @param option 图像选项枚举
 * @return 支持返回 true
 */
bool XImageIOHandler_supportsOption_base(const XImageIOHandler* self, XImageIOHandlerOption option);

/** @brief 获取基类保存的选项值，适用于未被子类重载的处理器。 */
bool XImageIOHandler_optionValue(const XImageIOHandler* self,
                                 XImageIOHandlerOption option,
                                 XImageIOHandlerOptionValue* out);

/**
 * @brief 保存由具体处理器接受的选项值。
 * @param self 目标处理器对象指针。
 * @param option 要保存的选项枚举。
 * @param value 选项值指针；内容会按值复制，字符串指针仍由调用方管理。
 * @note 这是供具体处理器重载 setOption() 使用的内部辅助函数；基类默认
 *       setOption() 不保存选项，以保持 Qt QImageIOHandler 的空实现语义。
 */
void XImageIOHandler_storeOptionValue(XImageIOHandler* self,
                                       XImageIOHandlerOption option,
                                       const void* value);

/**
 * @brief      虚函数：跳转到下一帧
 * @param self 目标 XImageIOHandler 对象指针
 * @return 跳转成功返回 true
 */
bool XImageIOHandler_jumpToNextImage_base(XImageIOHandler* self);

/**
 * @brief      虚函数：跳转到指定帧
 * @param self        目标 XImageIOHandler 对象指针
 * @param imageNumber 帧编号
 * @return 跳转成功返回 true
 */
bool XImageIOHandler_jumpToImage_base(XImageIOHandler* self, int imageNumber);

/**
 * @brief      虚函数：获取循环次数
 * @param self 目标 XImageIOHandler 对象指针
 * @return 循环次数
 */
int XImageIOHandler_loopCount_base(const XImageIOHandler* self);

/**
 * @brief      虚函数：获取帧数
 * @param self 目标 XImageIOHandler 对象指针
 * @return 帧数
 */
int XImageIOHandler_imageCount_base(const XImageIOHandler* self);

/**
 * @brief      虚函数：获取下一帧延迟（毫秒）
 * @param self 目标 XImageIOHandler 对象指针
 * @return 延迟毫秒数
 */
int XImageIOHandler_nextImageDelay_base(const XImageIOHandler* self);

/**
 * @brief      虚函数：获取当前帧编号
 * @param self 目标 XImageIOHandler 对象指针
 * @return 当前帧编号
 */
int XImageIOHandler_currentImageNumber_base(const XImageIOHandler* self);

/**
 * @brief      虚函数：获取当前帧矩形（按值返回）
 * @param self 目标 XImageIOHandler 对象指针
 * @return 当前帧矩形；`self`/虚表无效时返回零矩形（等价原「不写 out」+
 *         调用方预清零口径）
 * @note [按值返回 2026-11-25] 原 `void(self, XRect* out)` 出参入口已删除；
 *       虚表槽 `EXImageIOHandler_CurrentImageRect` 本身仍为
 *       `void(const XImageIOHandler*, XRect*)`（派生实现不变），本入口在
 *       内部预置零矩形后经槽分派并返回。
 */
XRect XImageIOHandler_currentImageRect_base(const XImageIOHandler* self);

/* ========== 静态工具 ========== */

/**
 * @brief      按图像处理器规则分配输出图像内存。
 * @param size   目标图像尺寸；宽度和高度必须都大于零。
 * @param format 目标像素格式；必须位于 Invalid 与 NImageFormats 之间。
 * @param image  输出图像对象；调用方负责先完成 XImage_init，成功后获得
 *               已分离的有效图像，失败时保留原有图像内容。
 * @return 参数、分配上限和内存均满足要求时返回 true，否则返回 false。
 * @note 对齐 Qt 6.8 QImageIOHandler::allocateImage：同尺寸同格式只执行
 *       detach；新分配按不低于 32 位的有效深度检查 QImageReader 的 MB
 *       上限，且失败不会覆盖输出图像。
 */
bool XImageIOHandler_allocateImage(const XSize* size, XImageFormat format, XImage* image);

/**
 * @brief 检查图像分配参数是否满足 Qt 的内存上限与整数边界。
 * @param size 目标图像尺寸；宽度和高度必须都大于零。
 * @param format 目标像素格式；必须是有效的 XImageFormat 值。
 * @return 参数可表示且不超过 XImageReader 当前分配上限时返回 true，
 *         否则返回 false；该函数不创建或修改任何 XImage 对象。
 * @note 供具体图像处理器在读取前执行与 QImageIOHandler::allocateImage
 *       相同的前置检查，尤其适用于不直接调用 allocateImage 的便携编解码器。
 */
bool XImageIOHandler_checkAllocation(const XSize* size, XImageFormat format);

#ifdef __cplusplus
}
#endif

/* XClass create API default-memory wrappers. */
#undef XImageIOHandler_create
#define XImageIOHandler_create() XImageIOHandler_create_ex(XCLASS_DEFAULT_MEMORY_TYPE)

#endif /* XGUI_ON */

#endif /* XIMAGEIOHANDLER_H */
