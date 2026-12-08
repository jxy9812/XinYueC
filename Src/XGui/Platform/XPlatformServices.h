/****************************************************************************
 * @file       XPlatformServices.h
 * @brief      平台桌面服务不透明接口。
 * @details    用于打开 URL/文件等外部资源；真正的 xdg-open/ShellExecute
 *             调用仅存在于 Drive，嵌入式后端安全返回 false。
 ****************************************************************************/
#ifndef XPLATFORMSERVICES_H
#define XPLATFORMSERVICES_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif
#include <stdbool.h>
#include "XString.h"
#include "XGuiConfig.h"
#include "XMemory.h"
#if XPLATFORMINTEGRATION_ON
typedef struct XPlatformServices XPlatformServices;
XPlatformServices* XPlatformServices_create_ex(XMemoryType memory);
#define XPlatformServices_create() \
    XPlatformServices_create_ex(XCLASS_DEFAULT_MEMORY_TYPE)
void XPlatformServices_destroy(XPlatformServices* self);
bool XPlatformServices_isAvailable(const XPlatformServices* self);
bool XPlatformServices_openUrl(XPlatformServices* self, const XString* url);
bool XPlatformServices_openUrl_2(XPlatformServices* self, const char* url);
/**
 * @brief      一次性外开（免建服务的便捷入口）。
 * @details    语义等价于「create → openUrl_2 → destroy」三步，但调用方
 *             只写一句。链接激活类调用点（XLabel 鼠标/键盘两条路径、
 *             XTextControl 控制器、XTextBrowser 两处）共用本入口，避免
 *             各处重复「建服务—开—销」样板。
 * @return     平台后端是否受理了本次外开；嵌入式/无桌面后端恒 false
 *             （调用方据此决定是否兜底发 linkActivated）。
 */
bool XPlatformServices_openUrlOnce(const char* url);
bool XPlatformServicesDriver_isAvailable(void);
bool XPlatformServicesDriver_openUrl(const char* url);
#endif
#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif
