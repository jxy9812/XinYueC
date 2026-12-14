/****************************************************************************
 * @file       XPlatformFontDatabase.c
 * @brief      平台无关字体家族快照实现。
 ****************************************************************************/
#if XGUI_ON

#include "XPlatformFontDatabase.h"
#include "XStringUtils.h"

#include "XAlgorithm.h"
#include "XString.h"
#include "XMemory.h"
#include "XFont.h"
#include "XFontFace.h"  /* XFont_face/XFontFace_kind（度量兜底的轮廓 face 判定）。 */
#include "XPainter.h"   /* XPainter_textWidth（度量兜底的 'i'/'W' 推进宽）。 */
#include "XClass.h"

/* 族名解析的平台后端头（与 XFontComboBox.c 的 fontconfig 档同判据）：
 * Linux 桌面用 fontconfig 的 FcFontMatch，Windows 用 GDI 的
 * GetTextFaceW；无字体 API 的嵌入式档两头文件都不包含，resolveFamily
 * 走 false 兜底。两个后端都已在根 CMakeLists 的链接表里。 */
#if defined(__linux__) && defined(XINYUE_C_HAS_FONTCONFIG)
#include <fontconfig/fontconfig.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

#if XPLATFORMINTEGRATION_ON
struct XPlatformFontDatabase
{ XMemoryType m_memory; XVector* m_families; bool m_valid; };

static void font_clear(XPlatformFontDatabase* self)
{
    size_t i, n;
    if (!self || !self->m_families) return;
    n = XVector_size_base((const XContainer*)self->m_families);
    for (i = 0; i < n; ++i) {
        XString** item = (XString**)XVector_at_base(self->m_families, (int64_t)i);
        if (item && *item) XClassDelete((XClass*)*item);
    }
    XVector_clear_base(self->m_families);
}

XPlatformFontDatabase* XPlatformFontDatabase_create_ex(XMemoryType memory)
{
    XPlatformFontDatabase* self = (XPlatformFontDatabase*)XMemory_malloc(
        sizeof(*self), memory);
    if (!self) return NULL;
    XMemset(self, 0, sizeof(*self));
    self->m_memory = memory; /* 记录分配器族: destroy 按同族配对释放。 */
    self->m_families = XVector_Create(XString*);
    if (!self->m_families) { XMemory_free(self, self->m_memory); return NULL; }
    self->m_valid = XPlatformFontDatabaseDriver_collect(self->m_families);
    return self;
}

void XPlatformFontDatabase_destroy(XPlatformFontDatabase* self)
{
    if (!self) return;
    font_clear(self);
    if (self->m_families) XClassDelete((XClass*)self->m_families);
    XMemory_free(self, self->m_memory);
}

bool XPlatformFontDatabase_isValid(const XPlatformFontDatabase* self)
{ return self && self->m_valid; }

XVector* XPlatformFontDatabase_families(const XPlatformFontDatabase* self)
{
    XVector* out;
    size_t i, n;
    if (!self || !self->m_families) return NULL;
    out = XVector_Create(XString*);
    if (!out) return NULL;
    n = XVector_size_base((const XContainer*)self->m_families);
    for (i = 0; i < n; ++i) {
        XString* const* item = (XString* const*)XVector_at_base(
            self->m_families, (int64_t)i);
        XString* copy = item && *item ? XString_create_copy(*item) : NULL;
        /* 容器不接管的拷贝就地释放：扩容失败后继续 push 只会逐条复制逐条丢。 */
        if (copy && !XVector_push_back_1_base(out, &copy)) {
            XClassDelete((XClass*)copy);
            break;
        }
    }
    return out;
}

bool XPlatformFontDatabase_hasFamily(const XPlatformFontDatabase* self,
                                     const XString* family)
{
    size_t i, n;
    if (!self || !self->m_families || !family) return false;
    n = XVector_size_base((const XContainer*)self->m_families);
    for (i = 0; i < n; ++i) {
        XString* const* item = (XString* const*)XVector_at_base(
            self->m_families, (int64_t)i);
        if (item && *item && XString_equals(*item, family, XChar_CaseSensitive))
            return true;
    }
    return false;
}

bool XPlatformFontDatabase_hasFamily_2(const XPlatformFontDatabase* self,
                                       const char* family)
{
    XString* tmp = NULL;
    bool ok;
    if (!family) return false;
    tmp = XString_create_utf8(family);
    if (!tmp) return false;
    ok = XPlatformFontDatabase_hasFamily(self, tmp);
    XClassDelete(tmp);
    return ok;
}

/* ==================== QFontInfo 等价的族名解析 ==================== */
/* Qt 6.8 参考：qfont.cpp:3102-3106 QFontInfo::family 返回 engine 的
 * fontDef.families[0]（真实匹配族）；qfontconfigdatabase.cpp:918-939
 * resolveFontFamilyAlias 用 FcConfigSubstitute+FcDefaultSubstitute 取
 * familyAfterSubstitution，但那只做别名替换、未知族原样回显（本机探针
 * 实测：substitute("NoSuchFamily#2026")="NoSuchFamily#2026"）；真正
 * 收敛到缺省族的是 FcFontMatch（probe: FcFontMatch("NoSuchFamily#2026")
 * ="思源黑体"，与 QFontInfo 一致）。故这里用 FcFontMatch。
 * 只读单例口径：沿用 XFontComboBox.c 的 FcConfigGetCurrent，不自建
 * FcInit/FcFini（本仓唯一的 FcInit 站点在 Drive 的 collect，重复配对会
 * 触发 fontconfig 全局泄漏，见 XPlatformFontDatabase_posix.c 文件头）。 */
bool XPlatformFontDatabase_resolveFamily(const char* family, char* out,
                                         size_t outCap)
{
    if (!out || outCap == 0) return false;
    out[0] = '\0';
#if defined(__linux__) && defined(XINYUE_C_HAS_FONTCONFIG)
    {
        FcPattern* pattern;
        FcPattern* matched;
        FcResult result;
        FcChar8* resolved = NULL;
        bool ok = false;
        if (!family) family = "";
        pattern = FcPatternCreate();
        if (!pattern) return false;
        if (family[0])
            FcPatternAddString(pattern, FC_FAMILY, (const FcChar8*)family);
        FcConfigSubstitute(NULL, pattern, FcMatchPattern);
        FcDefaultSubstitute(pattern);
        matched = FcFontMatch(NULL, pattern, &result);
        if (matched &&
            FcPatternGetString(matched, FC_FAMILY, 0, &resolved) ==
                FcResultMatch &&
            resolved && resolved[0])
        {
            size_t len = XStrlen((const char*)resolved);
            if (len < outCap) {
                XMemcpy(out, resolved, len + 1);
                ok = true;
            }
        }
        if (matched) FcPatternDestroy(matched);
        FcPatternDestroy(pattern);
        return ok;
    }
#elif defined(_WIN32)
    {
        /* GDI 真解析：LOGFONTW 填请求族名 ⇒ CreateFontIndirectW 让 GDI
         * 做族名映射/替身选择 ⇒ SelectObject 进 DC ⇒ GetTextFaceW 取
         * **真实选中 face 的族名**（对标 QFontInfo::family 的「窗口系统
         * 匹配字体」语义）。比 EnumFontFamiliesEx 的枚举名多一层真实匹配：
         * 未知族名被 GDI 落到系统缺省 face，GetTextFaceW 返回那个缺省族
         * 的实名；已知族名（含大小写差异）返回规范 face 族名。 */
        LOGFONTW lf;
        HFONT font;
        HFONT oldFont;
        HDC dc;
        wchar_t face[LF_FACESIZE];
        int n;
        const char* src = family ? family : "";
        size_t need = XStrlen(src);
        if (!src[0]) return false; /* 空串：GDI 无确定解析，交调用方兜底。 */
        XMemset(&lf, 0, sizeof(lf));
        lf.lfCharSet = DEFAULT_CHARSET;
        if (MultiByteToWideChar(CP_UTF8, 0, src, (int)need, lf.lfFaceName,
                                LF_FACESIZE) <= 0)
            return false;
        font = CreateFontIndirectW(&lf);
        if (!font) return false;
        dc = GetDC(NULL);
        if (!dc) { DeleteObject(font); return false; }
        /* GetTextFaceW 读的是 DC **当前选中**字体的 face——必须先 SelectObject
         * 选中刚创建的 font，否则读到系统缺省字体（未知族就永远解析成缺省
         * 而非请求族）。用完恢复原字体（屏幕 DC 是共享的，不恢复会污染别人）。 */
        oldFont = (HFONT)SelectObject(dc, font);
        if (!oldFont || oldFont == (HFONT)HGDI_ERROR) {
            /* 选中失败：GetTextFaceW 会读 DC 上原本的字体 ⇒ 族名假匹配。
             * 屏幕 DC 是共享的，失败路径同样要释放/恢复，不污染别人。 */
            ReleaseDC(NULL, dc);
            DeleteObject(font);
            return false;
        }
        face[0] = 0;
        n = GetTextFaceW(dc, LF_FACESIZE, face);
        if (n > 0) --n; /* GetTextFaceW 的返回值**含** NUL 终止符。 */
        if (oldFont) SelectObject(dc, oldFont);
        ReleaseDC(NULL, dc);
        DeleteObject(font);
        if (n <= 0) return false;
        n = WideCharToMultiByte(CP_UTF8, 0, face, n, out, (int)(outCap - 1),
                                NULL, NULL);
        if (n <= 0) { out[0] = '\0'; return false; }
        out[n] = '\0';
        return true;
    }
#else
    (void)family;
    return false; /* 无字体 API 的平台：不臆造族名，交调用方保留请求值。 */
#endif
}

/* ==================== QFontDatabase::isFixedPitch 等价判定 ==================== */
/* Qt 6.8 参考：QFontDatabase::isFixedPitch(family, style) 查平台字体数据库
 * 里该族的 face 元数据（FT face 的 FT_FACE_FLAG_FIXED_WIDTH），不是拿两个
 * 字符测推进宽。本库没有常驻 face 表，故按平台档直接问元数据：
 *   - Linux：fontconfig 的 FC_SPACING（FcFontMatch 解析后读）；
 *   - Windows：GDI 的 TMPF_FIXED_PITCH 位；
 * 取不到元数据（含命中族被替换成缺省族）才回落旧的 'i'/'W' 度量探测。
 * 度量探测与 XFontComboBox 旧实现同源：只认轮廓 face，未知族保守 false
 * （点阵回退的推进宽不具判别力）。 */

/** @brief 度量探测兜底：轮廓 face 且 'i'/'W' 推进宽相等判等宽。
 * @details 与 XFontComboBox.c 原 xfcb_familyIsFixedPitch 的探测同源；
 *          无法解析成轮廓 face 的族视为未知，保守判非等宽。 */
static bool xpfont_metricIsFixedPitch(const char* family)
{
    XFont font;
    const XFontFace* face;
    int wi;
    int ww;
    bool fixedPitch = false;
    if (!family || !family[0]) return false;
    XFont_init_ex(&font, family, 12, -1, false);
    face = XFont_face(&font);
    if (face && XFontFace_kind(face) == XFontFace_Outline) {
        wi = XPainter_textWidth(&font, "i");
        ww = XPainter_textWidth(&font, "W");
        fixedPitch = (wi > 0 && wi == ww);
    }
    XClassDeinit((XClass*)&font);
    return fixedPitch;
}

#if (defined(__linux__) && defined(XINYUE_C_HAS_FONTCONFIG)) || defined(_WIN32)
/** @brief ASCII 大小写不敏感的族名全等（平台匹配族名的大小写口径）。
 * @details fontconfig 的族名匹配不区分大小写，FcFontMatch 返回的是字体
 *          库里的规范名；GDI 的 face 名同理由字体决定。请求族名与命中
 *          族名只允许大小写不同，否则视为「命中族不是请求族」。 */
static bool xpfont_familyNameEquals(const char* a, const char* b)
{
    unsigned char ca;
    unsigned char cb;
    if (!a || !b) return false;
    while (*a && *b) {
        ca = (unsigned char)*a++;
        cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return *a == '\0' && *b == '\0';
}
#endif

bool XPlatformFontDatabase_isFixedPitch(const char* family)
{
    if (!family || !family[0]) return false;
#if defined(__linux__) && defined(XINYUE_C_HAS_FONTCONFIG)
    {
        FcPattern* pattern;
        FcPattern* matched;
        FcResult result;
        FcChar8* matchedFamily = NULL;
        int spacing = 0;
        bool haveSpacing = false;
        bool fixedPitch = false;
        pattern = FcPatternCreate();
        if (!pattern) return xpfont_metricIsFixedPitch(family);
        FcPatternAddString(pattern, FC_FAMILY, (const FcChar8*)family);
        /* 只读单例口径同 resolveFamily：不自建 FcInit/FcFini（配对理由见
         * Drive/Posix/Graphics/XPlatformFontDatabase_posix.c 文件头）。 */
        FcConfigSubstitute(NULL, pattern, FcMatchPattern);
        FcDefaultSubstitute(pattern);
        matched = FcFontMatch(NULL, pattern, &result);
        if (matched) {
            /* 只有命中请求族本身才采信 spacing：未知族会被 fontconfig
             * 收敛到缺省族，把缺省族的等宽属性当请求族的属性会是假阳性
             * （Qt 的 isFixedPitch 对数据库里不存在的族返回 false）。 */
            if (FcPatternGetString(matched, FC_FAMILY, 0, &matchedFamily) ==
                    FcResultMatch &&
                matchedFamily &&
                xpfont_familyNameEquals((const char*)matchedFamily, family)) {
                if (FcPatternGetInteger(matched, FC_SPACING, 0, &spacing) ==
                    FcResultMatch) {
                    /* 与 Qt 6.8 qfontconfigdatabase.cpp:486 逐字同判据：
                     * `fixedPitch = spacing_value >= FC_MONO` ⇒
                     * FC_MONO(100)/FC_CHARCELL(110) 判等宽，
                     * FC_DUAL(90)/FC_PROPORTIONAL(0) 判比例。 */
                    haveSpacing = true;
                    fixedPitch = (spacing >= FC_MONO);
                }
            }
            FcPatternDestroy(matched);
        }
        FcPatternDestroy(pattern);
        if (haveSpacing) return fixedPitch;
        /* 查不到 FC_SPACING（本机实测 DejaVu Sans 就没有该属性）⇒ 度量兜底。 */
        return xpfont_metricIsFixedPitch(family);
    }
#elif defined(_WIN32)
    {
        /* GDI 口径：CreateFontIndirectW 让 GDI 做族名匹配，GetTextFaceW
         * 复核选中的就是请求族，GetTextMetricsW 读 TMPF_FIXED_PITCH。
         * **该位语义是反的**（Windows 历史命名）：置位表示**非等宽**
         * （variable pitch），清零才是等宽；Qt 的 Windows 字体引擎同样按
         * `(tmPitchAndFamily & TMPF_FIXED_PITCH) == 0` 判等宽
         * （qwindowsfontdatabase.cpp:466、qwindowsfontdatabase_ft.cpp:152、
         *   qwindowsfontengine.cpp:212 三处同判据）。 */
        LOGFONTW lf;
        HFONT font;
        HFONT oldFont;
        HDC dc;
        TEXTMETRICW metrics;
        wchar_t face[LF_FACESIZE];
        char faceUtf8[LF_FACESIZE * 4 + 1];
        int n;
        size_t need = XStrlen(family);
        bool fixedPitch = false;
        bool haveMetrics = false;
        XMemset(&lf, 0, sizeof(lf));
        lf.lfHeight = -12;
        lf.lfCharSet = DEFAULT_CHARSET;
        if (MultiByteToWideChar(CP_UTF8, 0, family, (int)need, lf.lfFaceName,
                                LF_FACESIZE) <= 0)
            return xpfont_metricIsFixedPitch(family);
        font = CreateFontIndirectW(&lf);
        if (!font) return xpfont_metricIsFixedPitch(family);
        dc = GetDC(NULL);
        if (!dc) {
            DeleteObject(font);
            return xpfont_metricIsFixedPitch(family);
        }
        oldFont = (HFONT)SelectObject(dc, font);
        if (!oldFont || oldFont == (HFONT)HGDI_ERROR) {
            /* 选中失败 ⇒ 下面的 GetTextMetricsW 读的是 DC 原有字体，
             * TMPF_FIXED_PITCH 不是请求族的属性 ⇒ 回落度量探测，不臆造。 */
            ReleaseDC(NULL, dc);
            DeleteObject(font);
            return xpfont_metricIsFixedPitch(family);
        }
        face[0] = 0;
        n = GetTextFaceW(dc, LF_FACESIZE, face);
        if (n > 0) --n; /* GetTextFaceW 的返回值**含** NUL 终止符。 */
        if (n > 0 && GetTextMetricsW(dc, &metrics)) {
            int len = WideCharToMultiByte(CP_UTF8, 0, face, n, faceUtf8,
                                          (int)sizeof(faceUtf8) - 1, NULL, NULL);
            if (len > 0) {
                faceUtf8[len] = '\0';
                if (xpfont_familyNameEquals(faceUtf8, family)) {
                    fixedPitch =
                        ((metrics.tmPitchAndFamily & TMPF_FIXED_PITCH) == 0);
                    haveMetrics = true;
                }
            }
        }
        if (oldFont) SelectObject(dc, oldFont);
        ReleaseDC(NULL, dc);
        DeleteObject(font);
        if (haveMetrics) return fixedPitch;
        return xpfont_metricIsFixedPitch(family);
    }
#else
    return xpfont_metricIsFixedPitch(family); /* 无字体 API：度量兜底。 */
#endif
}

/* ==================== Task 2.16：默认字体与标准字号 ==================== */

XFont XPlatformFontDatabase_defaultFont(const XPlatformFontDatabase* self)
{
    XFont out;
    (void)self;
    XFont_init(&out);
    return out;
}

XVector* XPlatformFontDatabase_standardSizes(
        const XPlatformFontDatabase* self)
{
    static const int sizes[] = { 6, 7, 8, 9, 10, 11, 12, 14, 16, 18,
                                 20, 22, 24, 26, 28, 32, 36, 40, 44, 48,
                                 54, 60, 66, 72, 80, 88, 96 };
    XVector* list;
    size_t i;
    (void)self;
    list = XVector_Create(int);
    if (!list) return NULL;
    for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i)
        XVector_push_back_1_base(list, &sizes[i]);
    return list;
}

#endif /* XPLATFORMINTEGRATION_ON */

#endif /* XGUI_ON */
