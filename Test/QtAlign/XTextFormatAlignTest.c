/**
 * @file       XTextFormatAlignTest.c
 * @brief      XTextFormat 属性池 / XTextCharFormat / XTextBlockFormat ×
 *             Qt 6.8 QTextFormat 族对齐契约测试（§B16 W1-a 文本格式池）。
 * @details    对齐依据（Qt 6.8.3 原文，行号以函数名为锚）：
 *             - qtextformat.cpp setProperty/insertProperty（qtextformat.cpp
 *               :166-183、:1216-1227：属性无条件落表、同键覆盖否则追加）；
 *             - 各型 getter 的严格类型回落缺省（boolProperty :1042、
 *               intProperty :1059 含 LayoutDirection 特例=3、
 *               doubleProperty :1080 接受 Double/Float、stringProperty
 *               :1098、colorProperty :1116）；
 *             - merge（:940-965：type 不同不动、空表全量收、冲突 other
 *               优先、无效值清键）；operator==（:1362-1380）；
 *             - 缺省值表：fontWeight 未设 Normal=400（qtextformat.h:451）、
 *               superScriptBaseline 50.0 / subScriptBaseline 100.0/6.0 /
 *               baselineOffset 0.0（:548/:553/:558）、blockFormat alignment
 *               未设 AlignLeft=0x01（:622-624）、listFormat 构造缺省
 *               indent=1/start=1（qtextformat.cpp:2644-2648）、imageFormat
 *               构造落 ObjectType=ImageObject（:3387）、setFontFamily 写
 *               FontFamilies（qtextformat.h:417-419）、setFontUnderline 写
 *               TextUnderlineStyle（:473-474）、fontUnderline 读序
 *               TextUnderlineStyle→FontUnderline 回落（qtextformat.cpp
 *               :1638-1643）；
 *             - 文档侧：格式池对标 QTextFormatCollection 去重集合；
 *               markContentsDirty 的区间合并逐字对齐
 *               QTextDocumentPrivate::documentChange（qtextdocument_p.cpp
 *               :1229-1244）；markContentsDirty 公共语义
 *               （qtextdocument.cpp:615-625）。
 *
 *             覆盖：属性 set/get/has/clear/merge 逐项（含缺省值表对拍）、
 *             类型位与 Qt 同名属性值、文档格式池去重与 clone 重建、
 *             内联⇄属性格式转换桥往返等价（渲染路径逐字等价）、
 *             markContentsDirty 区间合并、copy/move/deinit 账目平。
 * @note       C99；所有栈实例显式 XTextFormat_deinit，文档 XClassDelete，
 *             漏删即运行器判 [LEAK]。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XTEXTDOCUMENT_ON

#include "XTextDocument.h"
#include "XTextDocumentLayout.h" /* markContentsDirty 的布局收口锁。 */
#include "XTextFormat.h"
#include "XMemory.h"
#include "XObject.h"

#if XINPUTMETHOD_ON
#include "XTextEdit.h"
#include "XPlainTextEdit.h"
#include "XWidget.h"
#include "XTextControl.h"
#include "XInputMethod.h"
#include "XVariant.h"
#include "XClass.h"
#include "XGeometry.h"
#endif

#include <math.h>
#include <string.h>

#define XTF_EPS 1e-9

/** @brief double 相等断言（小容差）。 */
static void xtf_eq_dbl(double a, double b, int line)
{
    xq_check_impl(fabs(a - b) <= XTF_EPS, "double equal", __FILE__, line,
                  "left=%.9f right=%.9f", a, b);
}
#define XTF_EQ_DBL(a, b) xtf_eq_dbl((a), (b), __LINE__)

/** @brief 释放 textFormatToCharFormat 输出的字符串字段（反向桥契约：
 *         字段由桥新建、归调用方释放）。 */
static void xtf_freeXTD(XTDCharFormat* f)
{
    if (!f) return;
    if (f->fontFamily) {
        XClassDelete(f->fontFamily);
        f->fontFamily = NULL;
    }
    if (f->anchorHref) {
        XClassDelete(f->anchorHref);
        f->anchorHref = NULL;
    }
}

/* ==================== ① 属性表 set/get/has/clear ==================== */

XQ_TEST(XTextFormat, propertyTable)
{
    XTextFormat f;
    const XVariant* v;

    XTextFormat_init(&f, XTextFormatType_CharFormat);
    XQ_CHECK(XTextFormat_isEmpty(&f));           /* 构造零属性（Qt:884-887） */
    XQ_EQ_I64(XTextFormat_propertyCount(&f), 0);
    XQ_EQ_I64(XTextFormat_type(&f), XTextFormatType_CharFormat);
    XQ_CHECK(XTextFormat_isValid(&f));

    /* set → has/property/getter 四型 */
    XTextFormat_setProperty_int(&f, XTextFormatProperty_FontWeight, 700);
    XTextFormat_setProperty_double(&f, XTextFormatProperty_FontPointSize,
                                   12.5);
    XTextFormat_setProperty_bool(&f, XTextFormatProperty_FontItalic, true);
    XTextFormat_setProperty_string(&f, XTextFormatProperty_AnchorHref,
                                   "https://example.com/");
    XTextFormat_setProperty_color(&f, XTextFormatProperty_ForegroundBrush,
                                  0xFF336699u);
    XQ_EQ_I64(XTextFormat_propertyCount(&f), 5);
    XQ_CHECK(XTextFormat_hasProperty(&f, XTextFormatProperty_FontWeight));
    XQ_CHECK(!XTextFormat_hasProperty(&f, XTextFormatProperty_BlockIndent));
    XQ_EQ_I64(XTextFormat_intProperty(&f, XTextFormatProperty_FontWeight),
              700);
    XTF_EQ_DBL(
        XTextFormat_doubleProperty(&f, XTextFormatProperty_FontPointSize),
        12.5);
    XQ_CHECK(XTextFormat_boolProperty(&f, XTextFormatProperty_FontItalic));
    XQ_EQ_STR(XTextFormat_stringProperty(&f, XTextFormatProperty_AnchorHref),
              "https://example.com/");
    XQ_EQ_I64(
        (long long)XTextFormat_colorProperty(
            &f, XTextFormatProperty_ForegroundBrush),
        (long long)0xFF336699u);
    v = XTextFormat_property(&f, XTextFormatProperty_FontWeight);
    XQ_CHECK_PTR(v);
    XQ_EQ_I64((long long)v->m_type, (long long)XVariantType_Int);
    /* 借用指针不释放（所有权契约） */

    /* 同键覆盖（Qt insertProperty 覆盖分支：条数不增） */
    XTextFormat_setProperty_int(&f, XTextFormatProperty_FontWeight, 400);
    XQ_EQ_I64(XTextFormat_propertyCount(&f), 5);
    XQ_EQ_I64(XTextFormat_intProperty(&f, XTextFormatProperty_FontWeight),
              400);

    /* clear → has=false、条数减一；清不存在的键不动 */
    XTextFormat_clearProperty(&f, XTextFormatProperty_FontItalic);
    XQ_CHECK(!XTextFormat_hasProperty(&f, XTextFormatProperty_FontItalic));
    XQ_EQ_I64(XTextFormat_propertyCount(&f), 4);
    XTextFormat_clearProperty(&f, XTextFormatProperty_BlockIndent);
    XQ_EQ_I64(XTextFormat_propertyCount(&f), 4);

    /* 类型不符回落缺省（getter 严格类型）：double 属性读 int → 0 */
    XQ_EQ_I64(XTextFormat_intProperty(&f, XTextFormatProperty_FontPointSize),
              0);
    /* int 属性读 double → 0.0 */
    XTF_EQ_DBL(XTextFormat_doubleProperty(&f, XTextFormatProperty_FontWeight),
               0.0);
    /* color 属性读 string → ""（Qt stringProperty 非 QString 型回落空串） */
    XQ_EQ_STR(XTextFormat_stringProperty(
                  &f, XTextFormatProperty_ForegroundBrush),
              "");
    XTextFormat_deinit(&f);
    XQ_CHECK(XTextFormat_isEmpty(&f)); /* deinit 复位空壳 */
    XQ_EQ_I64(XTextFormat_type(&f), XTextFormatType_InvalidFormat);
}

XQ_TEST(XTextFormat, defaultValueTable)
{
    XTextFormat f;
    XTextFormat_init(&f, XTextFormatType_CharFormat);

    /* intProperty 未设 → 0；LayoutDirection(0x801) 特例 → 3
     * （qtextformat.cpp:1062，LayoutDirectionAuto） */
    XQ_EQ_I64(XTextFormat_intProperty(&f, XTextFormatProperty_FontWeight),
              0);
    XQ_EQ_I64(
        XTextFormat_intProperty(&f, XTextFormatProperty_LayoutDirection), 3);
    /* doubleProperty 未设 → 0.0；boolProperty 未设 → false；
     * stringProperty 未设 → ""；colorProperty 未设 → 0（无效色） */
    XTF_EQ_DBL(XTextFormat_doubleProperty(&f, 0x2001), 0.0);
    XQ_CHECK(!XTextFormat_boolProperty(&f, XTextFormatProperty_FontItalic));
    XQ_EQ_STR(XTextFormat_stringProperty(&f, 0x2031), "");
    XQ_EQ_I64((long long)XTextFormat_colorProperty(&f, 0x821), 0);

    /* CharFormat 属性缺省表（「属性未设」分支） */
    XQ_EQ_I64(XTextCharFormat_fontWeight(&f), 400);            /* h:451 */
    XTF_EQ_DBL(XTextCharFormat_superScriptBaseline(&f), 50.0); /* h:548 */
    XTF_EQ_DBL(XTextCharFormat_subScriptBaseline(&f), 100.0 / 6.0); /* h:553 */
    XTF_EQ_DBL(XTextCharFormat_baselineOffset(&f), 0.0);       /* h:558 */
    XQ_EQ_I64(XTextCharFormat_underlineStyle(&f), 0); /* 未设 NoUnderline */
    XQ_EQ_I64(XTextCharFormat_verticalAlignment(&f), 0); /* AlignNormal */
    XQ_CHECK(!XTextCharFormat_fontItalic(&f));
    XQ_CHECK(!XTextCharFormat_fontUnderline(&f));
    XQ_CHECK(!XTextCharFormat_isAnchor(&f));
    XQ_CHECK(XTextCharFormat_fontFamily(&f) == NULL); /* 未设明确 NULL */

    /* BlockFormat 属性缺省表 */
    {
        XTextBlockFormat b;
        XTextBlockFormat_init(&b);
        XQ_CHECK(XTextFormat_isEmpty(&b)); /* 零缺省属性（cpp:2221） */
        XQ_EQ_I64(XTextBlockFormat_alignment(&b), 0x01); /* h:622-624 */
        XQ_EQ_I64(XTextBlockFormat_indent(&b), 0);
        XQ_EQ_I64(XTextBlockFormat_headingLevel(&b), 0);
        XTF_EQ_DBL(XTextBlockFormat_topMargin(&b), 0.0);
        XTF_EQ_DBL(XTextBlockFormat_bottomMargin(&b), 0.0);
        XTF_EQ_DBL(XTextBlockFormat_leftMargin(&b), 0.0);
        XTF_EQ_DBL(XTextBlockFormat_rightMargin(&b), 0.0);
        XTF_EQ_DBL(XTextBlockFormat_textIndent(&b), 0.0);
        XTF_EQ_DBL(XTextBlockFormat_lineHeight(&b), 0.0);
        XQ_EQ_I64(XTextBlockFormat_lineHeightType(&b), 0);
        XTextFormat_deinit(&b);
    }
    /* ListFormat 构造缺省（cpp:2644-2648）：indent=1、start=1 */
    {
        XTextListFormat l;
        XTextListFormat_init(&l);
        XQ_CHECK(!XTextFormat_isEmpty(&l));
        XQ_EQ_I64(XTextFormat_propertyCount(&l), 2);
        XQ_EQ_I64(XTextListFormat_indent(&l), 1);
        XQ_EQ_I64(XTextListFormat_start(&l), 1);
        XQ_EQ_I64(XTextListFormat_style(&l), 0); /* StyleUndefined */
        XTextFormat_deinit(&l);
    }
    XTextFormat_deinit(&f);
}

/* ==================== ② 类型位与同名属性值 ==================== */

XQ_TEST(XTextFormat, typeBits)
{
    XTextCharFormat c;
    XTextBlockFormat b;
    XTextListFormat l;
    XTextImageFormat img;
    XTextFormat plain;

    XTextCharFormat_init(&c);
    XTextBlockFormat_init(&b);
    XTextListFormat_init(&l);
    XTextImageFormat_init(&img);
    XTextFormat_init(&plain, XTextFormatType_FrameFormat);

    /* FormatType 数值逐一对齐 Qt（qtextformat.h:93-101） */
    XQ_EQ_I64(XTextFormat_type(&c), 2);
    XQ_EQ_I64(XTextFormat_type(&b), 1);
    XQ_EQ_I64(XTextFormat_type(&l), 3);
    XQ_EQ_I64(XTextFormat_type(&plain), 5);
    XQ_CHECK(XTextFormat_isCharFormat(&c));
    XQ_CHECK(XTextFormat_isBlockFormat(&b));
    XQ_CHECK(XTextFormat_isListFormat(&l));
    XQ_CHECK(XTextFormat_isFrameFormat(&plain));
    XQ_CHECK(!XTextFormat_isBlockFormat(&c));
    XQ_CHECK(!XTextFormat_isCharFormat(&b));

    /* ImageFormat：CharFormat + ObjectType=ImageObject(1)（cpp:3387） */
    XQ_EQ_I64(XTextFormat_type(&img), 2);
    XQ_CHECK(XTextFormat_isImageFormat(&img));
    XQ_CHECK(!XTextFormat_isImageFormat(&c));
    XQ_EQ_I64(
        XTextFormat_intProperty(&img, XTextFormatProperty_ObjectType), 1);

    /* setFontFamily 落 FontFamilies(0x1FE7)（h:417-419），不落旧键 0x2000 */
    XTextCharFormat_setFontFamily(&c, "Noto Sans CJK SC");
    XQ_CHECK(XTextFormat_hasProperty(&c, XTextFormatProperty_FontFamilies));
    XQ_CHECK(!XTextFormat_hasProperty(&c, 0x2000 /*FontFamily 旧键*/));
    XQ_EQ_STR(XTextCharFormat_fontFamily(&c), "Noto Sans CJK SC");

    /* setFontPointSize → FontPointSize(0x2001) double 承载 */
    XTextCharFormat_setFontPointSize(&c, 14.0);
    XTF_EQ_DBL(XTextCharFormat_fontPointSize(&c), 14.0);
    XQ_EQ_I64((long long)
                  XTextFormat_property(&c, XTextFormatProperty_FontPointSize)
                  ->m_type,
              (long long)XVariantType_Double);

    /* setFontUnderline 落 TextUnderlineStyle(0x2023)（h:473-474），
     * 不落 FontUnderline(0x2005) */
    XTextCharFormat_setFontUnderline(&c, true);
    XQ_CHECK(XTextFormat_hasProperty(&c,
                                     XTextFormatProperty_TextUnderlineStyle));
    XQ_CHECK(!XTextFormat_hasProperty(&c, XTextFormatProperty_FontUnderline));
    XQ_EQ_I64(
        XTextFormat_intProperty(&c, XTextFormatProperty_TextUnderlineStyle),
        XTextFormatUnderline_SingleUnderline);
    XQ_CHECK(XTextCharFormat_fontUnderline(&c));
    /* 兼容读：直接落 FontUnderline 旧键亦被 fontUnderline 认出
     * （qtextformat.cpp:1638-1643 的回落分支） */
    {
        XTextFormat legacy;
        XTextFormat_init(&legacy, XTextFormatType_CharFormat);
        XTextFormat_setProperty_bool(&legacy, XTextFormatProperty_FontUnderline,
                                     true);
        XQ_CHECK(XTextCharFormat_fontUnderline(&legacy));
        XTextFormat_deinit(&legacy);
    }

    /* BlockAlignment 语义：set(Justify=0x08) 原样落 0x1010 */
    XTextBlockFormat_setAlignment(&b, XTDAlignment_Justify);
    XQ_EQ_I64(XTextFormat_intProperty(&b, XTextFormatProperty_BlockAlignment),
              XTDAlignment_Justify);
    XQ_EQ_I64(XTextBlockFormat_alignment(&b), XTDAlignment_Justify);
    /* alignment 未设（0）回落 AlignLeft=0x01（h:622-624） */
    {
        XTextBlockFormat b2;
        XTextBlockFormat_init(&b2);
        XQ_EQ_I64(XTextBlockFormat_alignment(&b2), 0x01);
        XTextFormat_deinit(&b2);
    }

    /* ListStyle 数值一致：ListDisc=-1 …（h:733-743） */
    XTextListFormat_setStyle(&l, XTextFormatList_Decimal);
    XQ_EQ_I64(XTextListFormat_style(&l), -4);
    XTextListFormat_setNumberPrefix(&l, "(");
    XTextListFormat_setNumberSuffix(&l, ")");
    XQ_EQ_STR(XTextListFormat_numberPrefix(&l), "(");
    XQ_EQ_STR(XTextListFormat_numberSuffix(&l), ")");

    XTextFormat_deinit(&c);
    XTextFormat_deinit(&b);
    XTextFormat_deinit(&l);
    XTextFormat_deinit(&img);
    XTextFormat_deinit(&plain);
}

/* ==================== ①merge ==================== */

XQ_TEST(XTextFormat, merge)
{
    XTextFormat base;
    XTextFormat over;
    XTextFormat other;

    /* type 不同不动（cpp:943-945） */
    XTextFormat_init(&base, XTextFormatType_CharFormat);
    XTextFormat_init(&other, XTextFormatType_BlockFormat);
    XTextFormat_setProperty_int(&other, XTextFormatProperty_FontWeight, 700);
    XTextFormat_merge(&base, &other);
    XQ_CHECK(XTextFormat_isEmpty(&base));
    XTextFormat_deinit(&other);

    /* self 空 → 全量接收（cpp:947-950 的值语义等价）；冲突 other 优先 */
    XTextFormat_init(&over, XTextFormatType_CharFormat);
    XTextFormat_setProperty_int(&over, XTextFormatProperty_FontWeight, 700);
    XTextFormat_setProperty_string(&over, XTextFormatProperty_AnchorHref,
                                   "x");
    XTextFormat_setProperty_double(&over, XTextFormatProperty_FontPointSize,
                                   9.0);
    XTextFormat_merge(&base, &over);
    XQ_CHECK(XTextFormat_equal(&base, &over));
    XQ_EQ_I64(XTextFormat_intProperty(&base, XTextFormatProperty_FontWeight),
              700);
    XTF_EQ_DBL(XTextFormat_doubleProperty(&base,
                                          XTextFormatProperty_FontPointSize),
               9.0);
    XTextFormat_deinit(&over);

    /* 冲突 other 优先（cpp:958-960）、非冲突键保留 */
    XTextFormat_init(&over, XTextFormatType_CharFormat);
    XTextFormat_setProperty_int(&over, XTextFormatProperty_FontWeight, 500);
    XTextFormat_merge(&base, &over);
    XQ_EQ_I64(XTextFormat_intProperty(&base, XTextFormatProperty_FontWeight),
              500);
    XTF_EQ_DBL(XTextFormat_doubleProperty(&base,
                                          XTextFormatProperty_FontPointSize),
               9.0); /* 未冲突键不动 */
    XTextFormat_deinit(&over);

    /* 无效值清键（cpp:960-962：value 无效 → clearProperty）：
     * 先经 setProperty_value(id, NULL) 落一条无效值条目（Qt 同样无条件存） */
    {
        XTextFormat withNull;
        XTextFormat_init(&withNull, XTextFormatType_CharFormat);
        XTextFormat_setProperty_value(&withNull,
                                      XTextFormatProperty_AnchorHref, NULL);
        XQ_CHECK(XTextFormat_hasProperty(&withNull,
                                         XTextFormatProperty_AnchorHref));
        {
            const XVariant* v =
                XTextFormat_property(&withNull, XTextFormatProperty_AnchorHref);
            XQ_CHECK_PTR(v);
            XQ_EQ_I64((long long)v->m_type, (long long)XVariantType_NULL);
        }
        XTextFormat_merge(&base, &withNull);
        XQ_CHECK(!XTextFormat_hasProperty(&base,
                                          XTextFormatProperty_AnchorHref));
        XTextFormat_deinit(&withNull);
    }

    /* other 空表不动（cpp:952-954） */
    XTextFormat_init(&other, XTextFormatType_CharFormat);
    XTextFormat_merge(&base, &other);
    XQ_EQ_I64(XTextFormat_propertyCount(&base), 2);
    XTextFormat_deinit(&other);

    XTextFormat_deinit(&base);
}

XQ_TEST(XTextFormat, equal)
{
    XTextFormat a;
    XTextFormat b;
    XTextFormat_init(&a, XTextFormatType_CharFormat);
    XTextFormat_init(&b, XTextFormatType_CharFormat);

    /* 双空表相等（含无表 vs 空表不区分，cpp:1368-1373） */
    XQ_CHECK(XTextFormat_equal(&a, &b));
    XQ_CHECK(XTextFormat_equal(NULL, NULL));
    XQ_CHECK(!XTextFormat_equal(&a, NULL));

    XTextFormat_setProperty_int(&a, XTextFormatProperty_FontWeight, 700);
    XQ_CHECK(!XTextFormat_equal(&a, &b));
    XTextFormat_setProperty_int(&b, XTextFormatProperty_FontWeight, 700);
    XQ_CHECK(XTextFormat_equal(&a, &b));

    /* 键序无关：清了重设同键仍在同位置（线性表覆盖不增条）——换一条验证
     * 值不等即不等 */
    XTextFormat_setProperty_string(&a, XTextFormatProperty_AnchorHref, "p");
    XQ_CHECK(!XTextFormat_equal(&a, &b));
    XTextFormat_setProperty_string(&b, XTextFormatProperty_AnchorHref, "q");
    XQ_CHECK(!XTextFormat_equal(&a, &b));
    XTextFormat_setProperty_string(&b, XTextFormatProperty_AnchorHref, "p");
    XQ_CHECK(XTextFormat_equal(&a, &b));

    /* type 不同不等（cpp:1364-1366） */
    b.m_type = XTextFormatType_BlockFormat;
    XQ_CHECK(!XTextFormat_equal(&a, &b));

    XTextFormat_deinit(&a);
    XTextFormat_deinit(&b);
}

/* ==================== ④ copy/move/deinit 账目 ==================== */

XQ_TEST(XTextFormat, copyMoveAccount)
{
    XTextFormat src;
    XTextFormat dst;
    XTextFormat mv;

    XTextFormat_init(&src, XTextFormatType_CharFormat);
    XTextFormat_setProperty_string(&src, XTextFormatProperty_FontFamilies,
                                   "Serif");
    XTextFormat_setProperty_int(&src, XTextFormatProperty_FontWeight, 700);
    XTextFormat_setProperty_color(&src, XTextFormatProperty_ForegroundBrush,
                                  0xFF112233u);

    /* copy：深拷贝（源释放后目标仍可读） */
    XTextFormat_init(&dst, XTextFormatType_InvalidFormat);
    XTextFormat_copy(&dst, &src);
    XQ_CHECK(XTextFormat_equal(&dst, &src));
    XTextFormat_deinit(&src);
    XQ_EQ_STR(XTextCharFormat_fontFamily(&dst), "Serif");
    XQ_EQ_I64(XTextFormat_intProperty(&dst, XTextFormatProperty_FontWeight),
              700);
    XQ_EQ_I64((long long)XTextFormat_colorProperty(
                  &dst, XTextFormatProperty_ForegroundBrush),
              (long long)0xFF112233u);

    /* copy(NULL)：dst 复位空壳（防泄漏契约） */
    XTextFormat_copy(&dst, NULL);
    XQ_CHECK(XTextFormat_isEmpty(&dst));
    XQ_EQ_I64(XTextFormat_type(&dst), XTextFormatType_InvalidFormat);

    /* move：载荷转移、源空壳（_move 转移留壳契约） */
    XTextFormat_init(&src, XTextFormatType_CharFormat);
    XTextFormat_setProperty_string(&src, XTextFormatProperty_FontFamilies,
                                   "Mono");
    XTextFormat_setProperty_int(&src, XTextFormatProperty_FontWeight, 600);
    XTextFormat_init(&mv, XTextFormatType_CharFormat);
    XTextFormat_move(&mv, &src);
    XQ_EQ_I64(XTextFormat_propertyCount(&mv), 2);
    XQ_EQ_STR(XTextCharFormat_fontFamily(&mv), "Mono");
    XQ_EQ_I64(XTextFormat_intProperty(&mv, XTextFormatProperty_FontWeight),
              600);
    XQ_CHECK(XTextFormat_isEmpty(&src)); /* 空壳仍由调用方管理（已 deinit 态） */
    XTextFormat_deinit(&src);            /* 空壳 deinit 幂等 */
    XTextFormat_deinit(&mv);

    /* make 值返回便利 */
    {
        XTextFormat f = XTextFormat_make(XTextFormatType_ListFormat);
        XQ_EQ_I64(XTextFormat_type(&f), 3);
        XTextFormat_deinit(&f);
    }
    /* 重复 deinit 幂等 */
    XTextFormat_deinit(&dst);
    XTextFormat_deinit(&dst);
}

XQ_TEST(XTextFormat, nullGuards)
{
    /* 全入口 NULL 守卫（值对象安全性） */
    XQ_EQ_I64(XTextFormat_type(NULL), XTextFormatType_InvalidFormat);
    XQ_CHECK(!XTextFormat_isValid(NULL));
    XQ_CHECK(XTextFormat_isEmpty(NULL));
    XQ_EQ_I64(XTextFormat_propertyCount(NULL), 0);
    XQ_CHECK(!XTextFormat_hasProperty(NULL, 0x2003));
    XQ_CHECK(XTextFormat_property(NULL, 0x2003) == NULL);
    XQ_EQ_I64(XTextFormat_intProperty(NULL, 0x2003), 0);
    XTF_EQ_DBL(XTextFormat_doubleProperty(NULL, 0x2001), 0.0);
    XQ_CHECK(!XTextFormat_boolProperty(NULL, 0x2004));
    XQ_EQ_STR(XTextFormat_stringProperty(NULL, 0x2031), "");
    XQ_EQ_I64((long long)XTextFormat_colorProperty(NULL, 0x821), 0);
    XQ_CHECK(XTextCharFormat_fontFamily(NULL) == NULL);
    XQ_EQ_I64(XTextCharFormat_fontWeight(NULL), 400);
    XTF_EQ_DBL(XTextCharFormat_superScriptBaseline(NULL), 50.0);
    XTF_EQ_DBL(XTextCharFormat_subScriptBaseline(NULL), 100.0 / 6.0);
    XTF_EQ_DBL(XTextCharFormat_baselineOffset(NULL), 0.0);
    XQ_EQ_I64(XTextBlockFormat_alignment(NULL), 0x01);
    XQ_EQ_I64(XTextListFormat_style(NULL), 0);
    XQ_EQ_STR(XTextListFormat_numberPrefix(NULL), "");
    XQ_CHECK(!XTextFormat_isImageFormat(NULL));
    XTextFormat_setProperty_int(NULL, 0x2003, 1);          /* 不崩 */
    XTextFormat_setProperty_string(NULL, 0x2031, "x");     /* 不崩 */
    XTextFormat_clearProperty(NULL, 0x2003);               /* 不崩 */
    XTextFormat_merge(NULL, NULL);                         /* 不崩 */
    XQ_CHECK(XTextFormat_equal(NULL, NULL));
    XTextFormat_deinit(NULL);                              /* 不崩 */
    /* convert 类 NULL 目标守卫 */
    XTextCharFormat_convert(NULL, NULL);
    XTextBlockFormat_convert(NULL, NULL);
}

/* ==================== CharFormat 类型化入口 ==================== */

XQ_TEST(XTextCharFormat, typedApi)
{
    XTextCharFormat c;
    XTextCharFormat_init(&c);

    XTextCharFormat_setFontWeight(&c, 700);
    XQ_EQ_I64(XTextCharFormat_fontWeight(&c), 700);
    XTextCharFormat_setFontItalic(&c, true);
    XQ_CHECK(XTextCharFormat_fontItalic(&c));
    XTextCharFormat_setFontStrikeOut(&c, true);
    XQ_CHECK(XTextCharFormat_fontStrikeOut(&c));
    XTextCharFormat_setFontOverline(&c, true);
    XQ_CHECK(XTextCharFormat_fontOverline(&c));
    XTextCharFormat_setFontFixedPitch(&c, true);
    XQ_CHECK(XTextCharFormat_fontFixedPitch(&c));
    XTextCharFormat_setFontPixelSize(&c, 20);
    XQ_EQ_I64(XTextCharFormat_fontPixelSize(&c), 20);

    XTextCharFormat_setVerticalAlignment(
        &c, XTextFormatVerticalAlign_SuperScript);
    XQ_EQ_I64(XTextCharFormat_verticalAlignment(&c),
              XTextFormatVerticalAlign_SuperScript);

    XTextCharFormat_setSuperScriptBaseline(&c, 70.0);
    XTF_EQ_DBL(XTextCharFormat_superScriptBaseline(&c), 70.0);
    XTextCharFormat_setSubScriptBaseline(&c, 20.0);
    XTF_EQ_DBL(XTextCharFormat_subScriptBaseline(&c), 20.0);
    XTextCharFormat_setBaselineOffset(&c, -5.0);
    XTF_EQ_DBL(XTextCharFormat_baselineOffset(&c), -5.0);

    XTextCharFormat_setAnchor(&c, true);
    XQ_CHECK(XTextCharFormat_isAnchor(&c));
    XTextCharFormat_setAnchorHref(&c, "a.md#s1");
    XQ_EQ_STR(XTextCharFormat_anchorHref(&c), "a.md#s1");

    XTextCharFormat_setForeground(&c, 0xFF0000FFu);
    XQ_EQ_I64((long long)XTextCharFormat_foreground(&c),
              (long long)0xFF0000FFu);
    XTextCharFormat_clearForeground(&c);
    XQ_EQ_I64((long long)XTextCharFormat_foreground(&c), 0);
    XTextCharFormat_setBackground(&c, 0x88FFFF00u);
    XQ_EQ_I64((long long)XTextCharFormat_background(&c),
              (long long)0x88FFFF00u);
    XTextCharFormat_clearBackground(&c);
    XQ_EQ_I64((long long)XTextCharFormat_background(&c), 0);
    XTextCharFormat_setUnderlineColor(&c, 0xFFFF0000u);
    XQ_EQ_I64((long long)XTextCharFormat_underlineColor(&c),
              (long long)0xFFFF0000u);

    /* make 值返回 + convert 类型改写 */
    {
        XTextFormat generic = XTextFormat_make(XTextFormatType_BlockFormat);
        XTextCharFormat c2;
        XTextFormat_setProperty_int(&generic, XTextFormatProperty_FontWeight,
                                    300);
        XTextCharFormat_init(&c2);
        XTextCharFormat_convert(&c2, &generic);
        XQ_EQ_I64(XTextFormat_type(&c2), 2); /* 改写为 CharFormat */
        XQ_EQ_I64(XTextFormat_intProperty(&c2, XTextFormatProperty_FontWeight),
                  300); /* 属性随拷贝 */
        XTextFormat_deinit(&generic);
        XTextFormat_deinit(&c2);
    }
    XTextFormat_deinit(&c);
}

/* ==================== Block/List/Image 类型化入口 ==================== */

XQ_TEST(XTextBlockFormat, typedApi)
{
    XTextBlockFormat b;
    XTextBlockFormat_init(&b);

    XTextBlockFormat_setAlignment(&b, XTDAlignment_HCenter);
    XQ_EQ_I64(XTextBlockFormat_alignment(&b), XTDAlignment_HCenter);
    XTextBlockFormat_setTopMargin(&b, 1.5);
    XTextBlockFormat_setBottomMargin(&b, 2.5);
    XTextBlockFormat_setLeftMargin(&b, 3.5);
    XTextBlockFormat_setRightMargin(&b, 4.5);
    XTF_EQ_DBL(XTextBlockFormat_topMargin(&b), 1.5);
    XTF_EQ_DBL(XTextBlockFormat_bottomMargin(&b), 2.5);
    XTF_EQ_DBL(XTextBlockFormat_leftMargin(&b), 3.5);
    XTF_EQ_DBL(XTextBlockFormat_rightMargin(&b), 4.5);
    XTextBlockFormat_setTextIndent(&b, -8.0);
    XTF_EQ_DBL(XTextBlockFormat_textIndent(&b), -8.0);
    XTextBlockFormat_setIndent(&b, 3);
    XQ_EQ_I64(XTextBlockFormat_indent(&b), 3);
    XTextBlockFormat_setHeadingLevel(&b, 2);
    XQ_EQ_I64(XTextBlockFormat_headingLevel(&b), 2);
    XTextBlockFormat_setLineHeight(&b, 150.0,
                                   XTextFormatLineHeight_ProportionalHeight);
    XTF_EQ_DBL(XTextBlockFormat_lineHeight(&b), 150.0);
    XQ_EQ_I64(XTextBlockFormat_lineHeightType(&b),
              XTextFormatLineHeight_ProportionalHeight);
    XTextFormat_deinit(&b);
}

XQ_TEST(XTextListFormat, typedApi)
{
    XTextListFormat l;
    XTextFormat plain;

    XTextListFormat_init(&l);
    XTextListFormat_setStyle(&l, XTextFormatList_UpperRoman);
    XQ_EQ_I64(XTextListFormat_style(&l), -8);
    XTextListFormat_setIndent(&l, 4);
    XQ_EQ_I64(XTextListFormat_indent(&l), 4);
    XTextListFormat_setStart(&l, 7);
    XQ_EQ_I64(XTextListFormat_start(&l), 7);
    XTextFormat_deinit(&l);

    /* convert 不补构造缺省（对齐 QTextListFormat(const QTextFormat&) 直取） */
    XTextFormat_init(&plain, XTextFormatType_BlockFormat);
    XTextListFormat_init(&l);
    XTextListFormat_convert(&l, &plain);
    XQ_EQ_I64(XTextFormat_type(&l), 3);
    XQ_CHECK(XTextFormat_isEmpty(&l)); /* 源空 → 不落 indent/start */
    XTextFormat_deinit(&plain);
    XTextFormat_deinit(&l);
}

XQ_TEST(XTextImageFormat, typedApi)
{
    XTextImageFormat img;
    XTextImageFormat_init(&img);
    XQ_CHECK(XTextFormat_isImageFormat(&img));
    XTextImageFormat_setName(&img, "pic.png");
    XQ_EQ_STR(XTextImageFormat_name(&img), "pic.png");
    XTextImageFormat_setWidth(&img, 64.0);
    XTextImageFormat_setHeight(&img, 32.0);
    XTF_EQ_DBL(XTextImageFormat_width(&img), 64.0);
    XTF_EQ_DBL(XTextImageFormat_height(&img), 32.0);
    XTextFormat_deinit(&img);
}

/* ==================== ③ 文档格式池 ==================== */

XQ_TEST(XTextDocument, formatPool)
{
    XTextDocument* doc;
    XTDCharFormat fmt;
    const XTextFormat* f;

    doc = XTextDocument_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(doc != NULL);
    /* 空文档：池 0 */
    XQ_EQ_I64(XTextDocument_formatPoolCount(doc), 0);
    XQ_EQ_I64(XTextDocument_allFormats(doc, NULL, 0), 0);

    /* 同一格式两个片段 → 池 1 条、片段索引相同（去重） */
    XMemset(&fmt, 0, sizeof(fmt));
    fmt.bold = 1u;
    fmt.fgColor = 0xFF00FF00u;
    XQ_EQ_I64(XTextDocument_addFragment(doc, 0, "ab", &fmt), 0);
    XQ_EQ_I64(XTextDocument_addFragment(doc, 0, "cd", &fmt), 1);
    XQ_EQ_I64(XTextDocument_formatPoolCount(doc), 1);
    XQ_EQ_I64(XTextDocument_fragmentPoolIndex(doc, 0, 0),
              XTextDocument_fragmentPoolIndex(doc, 0, 1));
    XQ_EQ_I64(XTextDocument_fragmentPoolIndex(doc, 0, 0), 0);

    /* 池条目与内联格式逐字对得上（FontWeight=700、ForegroundBrush 同色） */
    XQ_EQ_I64(XTextDocument_allFormats(doc, &f, 1), 1);
    XQ_REQUIRE(f != NULL);
    XQ_EQ_I64(XTextCharFormat_fontWeight(f), 700);
    XQ_EQ_I64((long long)XTextCharFormat_foreground(f),
              (long long)0xFF00FF00u);

    /* 修改片段格式 → 池 2 条（旧条目保留：Qt formats[] 空洞同口径）；
     * 片段索引指向新条目 */
    XTextDocument_setFragmentBold(doc, 0, 1, false);
    XQ_EQ_I64(XTextDocument_formatPoolCount(doc), 2);
    {
        /* allFormats 的 out 是「指针数组」：cap=2 必须给 2 元数组
         * （单指针 f 取地址只装得下 cap=1，见上方用法） */
        const XTextFormat* fa[2];
        int i0 = XTextDocument_fragmentPoolIndex(doc, 0, 0);
        int i1 = XTextDocument_fragmentPoolIndex(doc, 0, 1);
        XQ_CHECK(i0 != i1);
        XQ_REQUIRE(i1 >= 0 && i1 < 2);
        XQ_EQ_I64(XTextDocument_allFormats(doc, fa, 2), 2);
        XQ_EQ_I64(XTextCharFormat_fontWeight(fa[i1]), 400);
        XQ_EQ_I64((long long)XTextCharFormat_foreground(fa[i1]),
                  (long long)0xFF00FF00u); /* 未改字段保持 */
    }

    /* 渲染路径逐字等价：内联 fmt 字段照旧可读（红线） */
    {
        const XTDFragment* frag = XTextDocument_fragment(doc, 0, 1);
        XQ_REQUIRE(frag != NULL);
        XQ_CHECK(frag->fmt.bold == 0u);
        XQ_EQ_I64((long long)frag->fmt.fgColor, (long long)0xFF00FF00u);
    }

    /* setHtml 解析路径同池（xtd_appendSpan 新建片段也登记） */
    XTextDocument_setHtml(doc, "<p><b>x</b><i>y</i></p>");
    XQ_CHECK(XTextDocument_formatPoolCount(doc) >= 2);
    {
        const XTDFragment* fb = XTextDocument_fragment(doc, 0, 0);
        const XTDFragment* fi = XTextDocument_fragment(doc, 0, 1);
        XQ_REQUIRE(fb != NULL);
        XQ_REQUIRE(fi != NULL);
        XQ_CHECK(fb->fmt.bold == 1u);
        XQ_CHECK(fi->fmt.italic == 1u);
        XQ_CHECK(XTextDocument_fragmentPoolIndex(doc, 0, 0) >= 0);
        XQ_CHECK(XTextDocument_fragmentPoolIndex(doc, 0, 1) >= 0);
    }

    /* clear 后池清空 */
    XTextDocument_clear(doc);
    XQ_EQ_I64(XTextDocument_formatPoolCount(doc), 0);

    /* clone：池随片段重建、渲染字段一致 */
    XTextDocument_setHtml(doc, "<p><b>bold</b><span style=\"color:#ff0000\">"
                               "red</span></p>");
    {
        XTextDocument* cp = XTextDocument_clone(doc);
        XQ_REQUIRE(cp != NULL);
        XQ_EQ_I64(XTextDocument_formatPoolCount(cp),
                  XTextDocument_formatPoolCount(doc));
        {
            const XTDFragment* sf = XTextDocument_fragment(doc, 0, 0);
            const XTDFragment* df = XTextDocument_fragment(cp, 0, 0);
            XQ_REQUIRE(sf != NULL);
            XQ_REQUIRE(df != NULL);
            XQ_CHECK(sf->fmt.bold == df->fmt.bold);
            XQ_CHECK(sf->fmt.fgColor == df->fmt.fgColor);
            XQ_CHECK(XTextDocument_fragmentPoolIndex(cp, 0, 0) >= 0);
        }
        XClassDelete((XClass*)cp);
    }
    XClassDelete((XClass*)doc);
}

XQ_TEST(XTextDocument, charFormatBridge)
{
    XTextDocument* doc;
    XTDCharFormat src;
    XTDCharFormat back;
    XTextFormat fmt;

    doc = XTextDocument_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(doc != NULL);

    /* 反向桥的输出壳必须先清零（桥按「调用方已提供空壳」契约先清旧
     * 字符串字段——未清零栈实例的字段是栈垃圾指针，xtd_formatClear
     * 会对其 XClassDelete）。 */
    XMemset(&back, 0, sizeof(back));

    /* 正向：内联 → 属性 */
    XMemset(&src, 0, sizeof(src));
    src.fontFamily = XString_create_utf8("Noto Serif CJK SC");
    src.anchorHref = XString_create_utf8("https://x.y/");
    src.bold = 1u;
    src.italic = 1u;
    src.underline = 1u;
    src.strikeOut = 1u;
    src.superScript = 1u;
    src.fgColor = 0xFF123456u;
    src.bgColor = 0x00ABCDEFu;
    src.fontPointSize = 18;
    XTextDocument_charFormatToTextFormat(&fmt, &src);
    XQ_EQ_I64(XTextFormat_type(&fmt), 2);
    XQ_EQ_STR(XTextCharFormat_fontFamily(&fmt), "Noto Serif CJK SC");
    XQ_EQ_STR(XTextCharFormat_anchorHref(&fmt), "https://x.y/");
    XQ_EQ_I64(XTextCharFormat_fontWeight(&fmt), 700);
    XQ_CHECK(XTextCharFormat_fontItalic(&fmt));
    XQ_CHECK(XTextCharFormat_fontUnderline(&fmt));
    XQ_CHECK(XTextCharFormat_fontStrikeOut(&fmt));
    XQ_EQ_I64(XTextCharFormat_verticalAlignment(&fmt),
              XTextFormatVerticalAlign_SuperScript);
    XQ_EQ_I64((long long)XTextCharFormat_foreground(&fmt),
              (long long)0xFF123456u);
    XQ_EQ_I64((long long)XTextCharFormat_background(&fmt),
              (long long)0x00ABCDEFu);
    XTF_EQ_DBL(XTextCharFormat_fontPointSize(&fmt), 18.0);

    /* 反向：属性 → 内联，逐字段等价（渲染路径读取等价验证） */
    XTextDocument_textFormatToCharFormat(&back, &fmt);
    XQ_CHECK(back.fontFamily != NULL);
    XQ_EQ_STR(XString_toUtf8(back.fontFamily), "Noto Serif CJK SC");
    XQ_CHECK(back.anchorHref != NULL);
    XQ_EQ_STR(XString_toUtf8(back.anchorHref), "https://x.y/");
    XQ_CHECK(back.bold == 1u);
    XQ_CHECK(back.italic == 1u);
    XQ_CHECK(back.underline == 1u);
    XQ_CHECK(back.strikeOut == 1u);
    XQ_CHECK(back.superScript == 1u);
    XQ_CHECK(back.subScript == 0u);
    XQ_EQ_I64((long long)back.fgColor, (long long)0xFF123456u);
    XQ_EQ_I64((long long)back.bgColor, (long long)0x00ABCDEFu);
    XQ_EQ_I64((long long)back.fontPointSize, 18);
    xtf_freeXTD(&back); /* 测试侧释放反向桥新建的字符串字段 */

    /* 字重→bold 阈值：400→非粗、500→粗 */
    XTextFormat_init(&fmt, XTextFormatType_CharFormat);
    XTextFormat_setProperty_int(&fmt, XTextFormatProperty_FontWeight, 400);
    XTextDocument_textFormatToCharFormat(&back, &fmt);
    XQ_CHECK(back.bold == 0u);
    xtf_freeXTD(&back);
    XTextFormat_setProperty_int(&fmt, XTextFormatProperty_FontWeight, 500);
    XTextDocument_textFormatToCharFormat(&back, &fmt);
    XQ_CHECK(back.bold == 1u);
    xtf_freeXTD(&back);
    /* TextUnderlineStyle 读序（fontUnderline 同序）：非 Single 风格→非下划线 */
    XTextFormat_setProperty_int(&fmt,
                                XTextFormatProperty_TextUnderlineStyle,
                                XTextFormatUnderline_DotLine);
    XTextDocument_textFormatToCharFormat(&back, &fmt);
    XQ_CHECK(back.underline == 0u);
    xtf_freeXTD(&back);
    XTextFormat_deinit(&fmt);

    /* 空/NULL 桥守卫 */
    XTextDocument_charFormatToTextFormat(&fmt, NULL);
    XQ_CHECK(XTextFormat_isEmpty(&fmt));
    XTextDocument_textFormatToCharFormat(&back, NULL);
    XQ_CHECK(back.fontFamily == NULL && back.anchorHref == NULL);

    /* src 的字符串字段归本用例释放（桥只读不接管） */
    if (src.fontFamily) XClassDelete(src.fontFamily);
    if (src.anchorHref) XClassDelete(src.anchorHref);

    XClassDelete((XClass*)doc);
}

/* ==================== markContentsDirty ==================== */

XQ_TEST(XTextDocument, markContentsDirty)
{
    XTextDocument* doc =
        XTextDocument_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XQ_REQUIRE(doc != NULL);

    /* 清空文档自建布局器：本用例锁的是「无布局器时脏区保留待查询」
     * 分支（Qt 的 `if (d->lout)` 不成立）。有布局器时的「通知 + 复位」
     * 口径见下方 markContentsDirtyNotifiesLayout。 */
    XTextDocument_setDocumentLayout_ref(doc, NULL);

    /* 初值无脏区 */
    XQ_CHECK(!XTextDocument_isContentsDirty(doc));
    XQ_EQ_I64(XTextDocument_contentsDirtyFrom(doc), -1);
    XQ_EQ_I64(XTextDocument_contentsDirtyLength(doc), 0);

    /* 首次登记：from=10 length=5 */
    XTextDocument_markContentsDirty(doc, 10, 5);
    XQ_CHECK(XTextDocument_isContentsDirty(doc));
    XQ_EQ_I64(XTextDocument_contentsDirtyFrom(doc), 10);
    XQ_EQ_I64(XTextDocument_contentsDirtyLength(doc), 5);

    /* 区间合并（qtextdocument_p.cpp:1238-1243）：前扩 → from=0,
     * end=max(3,15)=15, diff=max(0,15-0-5)=10 → length=15 */
    XTextDocument_markContentsDirty(doc, 0, 3);
    XQ_EQ_I64(XTextDocument_contentsDirtyFrom(doc), 0);
    XQ_EQ_I64(XTextDocument_contentsDirtyLength(doc), 15);

    /* 内含区间不扩：from=5 length=4 → end=max(9,15)=15, diff=0 → 不变 */
    XTextDocument_markContentsDirty(doc, 5, 4);
    XQ_EQ_I64(XTextDocument_contentsDirtyFrom(doc), 0);
    XQ_EQ_I64(XTextDocument_contentsDirtyLength(doc), 15);

    /* 后扩：from=20 length=2 → end=max(22,15)=22, diff=7 → length=22 */
    XTextDocument_markContentsDirty(doc, 20, 2);
    XQ_EQ_I64(XTextDocument_contentsDirtyFrom(doc), 0);
    XQ_EQ_I64(XTextDocument_contentsDirtyLength(doc), 22);

    /* 复位（布局消费方收口；Qt lout 回调后 docChangeFrom=-1 同款） */
    XTextDocument_resetContentsDirty(doc);
    XQ_CHECK(!XTextDocument_isContentsDirty(doc));
    XQ_EQ_I64(XTextDocument_contentsDirtyFrom(doc), -1);
    XQ_EQ_I64(XTextDocument_contentsDirtyLength(doc), 0);

    /* 复位后重新登记走首次分支 */
    XTextDocument_markContentsDirty(doc, 7, 2);
    XQ_EQ_I64(XTextDocument_contentsDirtyFrom(doc), 7);
    XQ_EQ_I64(XTextDocument_contentsDirtyLength(doc), 2);

    /* NULL 守卫 */
    XTextDocument_markContentsDirty(NULL, 0, 0);
    XQ_CHECK(!XTextDocument_isContentsDirty(NULL));
    XTextDocument_resetContentsDirty(NULL);

    XClassDelete((XClass*)doc);
}

/**
 * @brief markContentsDirty 在有布局器时通知布局器并复位脏区（无布局器时保留）。
 * @details Qt 6.8.3 QTextDocument::markContentsDirty（qtextdocument.cpp:
 *          615-625）：
 *          `d->documentChange(from, length);
 *           if (!d->inContentsChange) {
 *               if (d->lout) {
 *                   d->lout->documentChanged(d->docChangeFrom,
 *                                            d->docChangeOldLength,
 *                                            d->docChangeLength);
 *                   d->docChangeFrom = -1;
 *               }
 *           }`
 *          ⇒ 有布局器：通知后 docChangeFrom 复位（isContentsDirty false）；
 *          无布局器：脏区保留供查询。改前两者都保留（注释自述「不伪造
 *          布局回调」）。
 */
XQ_TEST(XTextDocument, markContentsDirtyNotifiesLayout)
{
    XTextDocument* doc = XTextDocument_create();
    XTextDocumentLayout* lay;
    XQ_REQUIRE(doc != NULL);
    lay = XTextDocumentLayout_create();
    XQ_REQUIRE(lay != NULL);

    /* 有布局器（接管档）：登记即通知并复位（Qt `if (d->lout)` 分支）。 */
    XTextDocument_setDocumentLayout_ref(doc, lay);
    XTextDocument_markContentsDirty(doc, 2, 5);
    XQ_CHECK_MSG(!XTextDocument_isContentsDirty(doc),
                 "有布局器时 markContentsDirty 应通知后复位 docChangeFrom");
    XQ_EQ_I64(XTextDocument_contentsDirtyFrom(doc), -1);
    XQ_EQ_I64(XTextDocument_contentsDirtyLength(doc), 0);

    /* 无布局器：脏区保留（供查询/下次布局收口）。 */
    XTextDocument_setDocumentLayout_ref(doc, NULL); /* 释放自建布局器。 */
    XTextDocument_markContentsDirty(doc, 4, 3);
    XQ_CHECK(XTextDocument_isContentsDirty(doc));
    XQ_EQ_I64(XTextDocument_contentsDirtyFrom(doc), 4);
    XQ_EQ_I64(XTextDocument_contentsDirtyLength(doc), 3);

    XClassDelete((XClass*)doc);
}

/* ==================== 既有渲染路径回归护栏（红线） ==================== */

XQ_TEST(XTextDocument, renderFieldsUnchanged)
{
    XTextDocument* doc =
        XTextDocument_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XTDCharFormat fmt;
    XQ_REQUIRE(doc != NULL);

    /* setHtml → toHtml 往返 + 内联字段逐字读取（格式池影子层不干扰；
     * span style 子集仅 background-color，前景色走 <font color>） */
    XTextDocument_setHtml(doc, "<p>plain <b>bold</b> <i>it</i> "
                               "<u>ul</u> <s>st</s> "
                               "<font color=\"#ff0000\">red</font> "
                               "<sup>sup</sup> <sub>sub</sub></p>");
    {
        char* html = XTextDocument_toHtml(doc);
        XQ_REQUIRE(html != NULL);
        XQ_CHECK(strstr(html, "<b>") != NULL);
        XQ_CHECK(strstr(html, "<i>") != NULL);
        XQ_CHECK(strstr(html, "<u>") != NULL);
        XQ_CHECK(strstr(html, "<s>") != NULL);
        XQ_CHECK(strstr(html, "ff0000") != NULL);
        XQ_CHECK(strstr(html, "<sup>") != NULL);
        XQ_CHECK(strstr(html, "<sub>") != NULL);
        XFree_System(html);
    }
    {
        const XTDFragment* f0 = XTextDocument_fragment(doc, 0, 0);
        XQ_REQUIRE(f0 != NULL);
        XQ_CHECK(f0->fmt.bold == 0u && f0->fmt.italic == 0u);
        XQ_CHECK(XTextDocument_fragmentPoolIndex(doc, 0, 0) >= 0);
    }
    /* setPlainText 走 xtd_clearBlocksOnly（池清空）→ fill 装入片段重新
     * 入池：装入的空格式片段占 idx 0，addFragment 的 italic 片段占 idx 1 */
    XMemset(&fmt, 0, sizeof(fmt));
    fmt.italic = 1u;
    XTextDocument_setPlainText(doc, "hello");
    XQ_EQ_I64(XTextDocument_formatPoolCount(doc), 1);
    XQ_EQ_I64(XTextDocument_fragmentPoolIndex(doc, 0, 0), 0);
    XTextDocument_addFragment(doc, 0, "world", &fmt);
    XQ_EQ_I64(XTextDocument_formatPoolCount(doc), 2);
    {
        const XTDFragment* f1 = XTextDocument_fragment(doc, 0, 1);
        XQ_REQUIRE(f1 != NULL);
        XQ_CHECK(f1->fmt.italic == 1u);
        XQ_EQ_I64(XTextDocument_fragmentPoolIndex(doc, 0, 1), 1);
        /* 池条目逐条核对：idx0=装入片段的零值格式(桥确定性映射恒落
         * bool 组四属性,非空表)、idx1=FontItalic=true;
         * fragmentPoolIndex 取回的条目与片段格式一致（索引真值非残留假 0） */
        {
            const XTextFormat* pf[2];
            XQ_EQ_I64(XTextDocument_allFormats(doc, pf, 2), 2);
            XQ_EQ_I64(XTextFormat_propertyCount(pf[0]), 4);
            XQ_EQ_I64(XTextCharFormat_fontWeight(pf[0]), 400);
            XQ_CHECK(!XTextFormat_boolProperty(
                pf[0], XTextFormatProperty_FontItalic));
            XQ_CHECK(XTextFormat_boolProperty(
                pf[1], XTextFormatProperty_FontItalic));
            XQ_CHECK(XTextFormat_boolProperty(
                pf[XTextDocument_fragmentPoolIndex(doc, 0, 1)],
                XTextFormatProperty_FontItalic));
        }
    }
    /* undo 快照恢复（setPlainTextNoHistory→fill 路径）后池与内容同步
     * 重建：恢复 "hello" 单片段空格式——池 1 条、索引真值 0、italic=0 */
    XTextDocument_undo(doc);
    {
        char* plain = XTextDocument_toPlainText(doc);
        XQ_REQUIRE(plain != NULL);
        XQ_EQ_STR(plain, "hello");
        XFree_System(plain);
    }
    XQ_EQ_I64(XTextDocument_formatPoolCount(doc), 1);
    {
        const XTDFragment* fu = XTextDocument_fragment(doc, 0, 0);
        const XTextFormat* pu = NULL;
        XQ_REQUIRE(fu != NULL);
        XQ_CHECK(fu->fmt.italic == 0u); /* 快照文本无格式 */
        XQ_EQ_I64(XTextDocument_fragmentPoolIndex(doc, 0, 0), 0);
        XQ_EQ_I64(XTextDocument_allFormats(doc, &pu, 1), 1);
        XQ_REQUIRE(pu != NULL);
        /* 池条目=零值内联格式的桥映射(bool 组四属性、无色无族),与内联一致 */
        XQ_EQ_I64(XTextFormat_propertyCount(pu), 4);
        XQ_EQ_I64(XTextCharFormat_fontWeight(pu), 400);
        XQ_CHECK(!XTextFormat_boolProperty(
            pu, XTextFormatProperty_FontItalic));
        XQ_EQ_I64((long long)XTextCharFormat_foreground(pu), 0);
        XQ_CHECK(XTextCharFormat_fontFamily(pu) == NULL);
    }
    XClassDelete((XClass*)doc);
}

/* ==================== 属性表守卫（B5 栈垃圾根修） ==================== */

/** @brief 把栈实例伪造成「同址上一轮对象是 XVector」的残留：整块 0xA5
 *         填充（m_type / 计数 / 数据指针全是垃圾），**只**把 m_props 虚表
 *         设成真 XVector_class_init()。旧守卫（只比虚表）会判「已初始化」，
 *         随后 init/deinit 按 m_size=0xA5A5A5A5A5A5A5A5 遍历野属性表。 */
static void xtf_poisonStaleVector(XTextFormat* f)
{
    XMemset(f, 0xA5, sizeof(*f));
    XClassGetVtable(&f->m_props) = XVector_class_init();
}

/** @brief ① 未 init（全 0xA5）栈对象：属性读写/clear/deinit 一律不崩，
 *         且 init 后恢复正常。 */
XQ_TEST(XTextFormat, uninitStackGuards)
{
    XTextFormat f;

    XMemset(&f, 0xA5, sizeof(f)); /* 未 init 的栈垃圾（虚表/类型都非真值） */
    /* 读侧：按「无属性表」回落，不 deref 垃圾（旧实现这里就读野计数了） */
    XQ_EQ_I64(XTextFormat_propertyCount(&f), 0);
    XQ_CHECK(!XTextFormat_hasProperty(&f, XTextFormatProperty_FontWeight));
    XQ_CHECK(XTextFormat_property(&f, XTextFormatProperty_FontWeight) == NULL);
    XQ_EQ_I64(XTextFormat_intProperty(&f, XTextFormatProperty_FontWeight), 0);
    XTF_EQ_DBL(XTextFormat_doubleProperty(&f, XTextFormatProperty_FontPointSize),
               0.0);
    XQ_CHECK(!XTextFormat_boolProperty(&f, XTextFormatProperty_FontItalic));
    XQ_EQ_STR(XTextFormat_stringProperty(&f, XTextFormatProperty_AnchorHref),
              "");
    XQ_EQ_I64((long long)XTextFormat_colorProperty(
                  &f, XTextFormatProperty_ForegroundBrush),
              0);

    /* 写侧：静默忽略（不建表、不崩；此时若按「已初始化」处理就会
     * deinit/遍历垃圾 ⇒ 段错误） */
    XTextFormat_setProperty_int(&f, XTextFormatProperty_FontWeight, 700);
    XTextFormat_setProperty_double(&f, XTextFormatProperty_FontPointSize, 12.0);
    XTextFormat_setProperty_bool(&f, XTextFormatProperty_FontItalic, true);
    XTextFormat_setProperty_string(&f, XTextFormatProperty_AnchorHref, "x");
    XTextFormat_setProperty_color(&f, XTextFormatProperty_ForegroundBrush,
                                  0xFF000000u);
    XTextFormat_clearProperty(&f, XTextFormatProperty_FontWeight);
    XQ_EQ_I64(XTextFormat_propertyCount(&f), 0);

    /* deinit 无效对象：只清壳（不碰野属性表），并落 Invalid 类型
     * （否则 memset 后 type=0 会让 isValid 误报真） */
    XTextFormat_deinit(&f);
    XQ_EQ_I64(XTextFormat_type(&f), XTextFormatType_InvalidFormat);
    XQ_CHECK(!XTextFormat_isValid(&f));
    XQ_EQ_I64(XTextFormat_propertyCount(&f), 0);
    XTextFormat_deinit(&f); /* 幂等 */

    /* 同一地址就地 init（正是 B5 的真实形态）：防呆生效、属性读写正常 */
    XTextFormat_init(&f, XTextFormatType_CharFormat);
    XQ_CHECK(XTextFormat_isValid(&f));
    XQ_EQ_I64(XTextFormat_type(&f), XTextFormatType_CharFormat);
    XTextFormat_setProperty_int(&f, XTextFormatProperty_FontWeight, 700);
    XQ_EQ_I64(XTextFormat_propertyCount(&f), 1);
    XQ_EQ_I64(XTextFormat_intProperty(&f, XTextFormatProperty_FontWeight), 700);
    XTextFormat_deinit(&f);
    XQ_EQ_I64(XTextFormat_propertyCount(&f), 0);
}

/** @brief ② 假 m_type 一律判无效：残留真虚表 + 0xA5 垃圾类型（B5 现场），
 *         以及空表 + 白名单外类型；白名单内的 UserFormat 反而必须可用。 */
XQ_TEST(XTextFormat, stalePropsPoison)
{
    XTextFormat f;

    /* B5 现场：m_props 虚表是真 XVector_class_init()，其余全是 0xA5 垃圾
     * ⇒ 类型白名单判无效（旧实现只看虚表 ⇒ 判已初始化 ⇒ 段错误） */
    xtf_poisonStaleVector(&f);
    XQ_EQ_I64(XTextFormat_propertyCount(&f), 0);
    XQ_CHECK(!XTextFormat_hasProperty(&f, XTextFormatProperty_FontWeight));
    XQ_CHECK(XTextFormat_property(&f, XTextFormatProperty_FontWeight) == NULL);
    XTextFormat_setProperty_int(&f, XTextFormatProperty_FontWeight, 700);
    XTextFormat_clearProperty(&f, XTextFormatProperty_FontWeight);
    XQ_EQ_I64(XTextFormat_propertyCount(&f), 0);
    /* init 走防呆分支：不 deinit 野属性表（真 deinit 会按 0xA5A5… 计数
     * 遍历野元素），整清后重建，属性立即能用 */
    XTextFormat_init(&f, XTextFormatType_CharFormat);
    XQ_EQ_I64(XTextFormat_type(&f), XTextFormatType_CharFormat);
    XTextFormat_setProperty_int(&f, XTextFormatProperty_FontWeight, 700);
    XQ_EQ_I64(XTextFormat_propertyCount(&f), 1);
    XTextFormat_deinit(&f);
    /* 垃圾对象 deinit 后是 Invalid 空壳（不崩、不残留 isValid=true） */
    XQ_EQ_I64(XTextFormat_type(&f), XTextFormatType_InvalidFormat);

    /* 虚表真、表空，只把 m_type 种成白名单外的假值（0 / 4 / 0x5A5A5A5A）：
     * 判无效 ⇒ 属性写入忽略；deinit 只清壳（空表无载荷 ⇒ 不泄漏） */
    {
        static const int kBadTypes[3] = { 0, 4, 0x5A5A5A5A };
        int i;
        for (i = 0; i < 3; ++i) {
            XMemset(&f, 0, sizeof(f));
            XVector_init(&f.m_props, sizeof(XTextFormatProperty), false);
            f.m_type = kBadTypes[i]; /* 假类型（0xA5/0xFF 系填充同属此列） */
            XQ_EQ_I64(XTextFormat_propertyCount(&f), 0);
            XTextFormat_setProperty_int(&f, XTextFormatProperty_FontWeight,
                                        700);
            XQ_EQ_I64(XTextFormat_propertyCount(&f), 0);
            XTextFormat_deinit(&f);
            XQ_EQ_I64(XTextFormat_type(&f), XTextFormatType_InvalidFormat);
        }
    }

    /* 白名单边界：UserFormat(100) 是 FormatType 的合法尾值（qtextformat.h
     * :100），必须照常可用——白名单不能把枚举内的值误杀 */
    XTextFormat_init(&f, XTextFormatType_UserFormat);
    XQ_EQ_I64(XTextFormat_type(&f), XTextFormatType_UserFormat);
    XTextFormat_setProperty_int(&f, XTextFormatProperty_UserProperty, 42);
    XQ_EQ_I64(XTextFormat_propertyCount(&f), 1);
    XQ_EQ_I64(XTextFormat_intProperty(&f, XTextFormatProperty_UserProperty), 42);
    XTextFormat_deinit(&f);
}

/** @brief ③ 正常 init/deinit/copy/move 往返仍工作；且空表拷贝/移动/merge
 *         之后目标仍是「可继续 setProperty 的活空格式」（死壳回归锁）。 */
XQ_TEST(XTextFormat, emptyRoundTrip)
{
    XTextFormat src;
    XTextFormat dst;
    XTextFormat mv;
    XTextFormat e1;
    XTextFormat e2;

    /* 非空往返：copy 深拷贝 → 源释放后目标仍可读 */
    XTextFormat_init(&src, XTextFormatType_CharFormat);
    XTextFormat_setProperty_string(&src, XTextFormatProperty_FontFamilies,
                                   "Serif");
    XTextFormat_setProperty_int(&src, XTextFormatProperty_FontWeight, 700);
    XTextFormat_init(&dst, XTextFormatType_BlockFormat);
    XTextFormat_copy(&dst, &src);
    XQ_CHECK(XTextFormat_equal(&dst, &src));
    XQ_EQ_I64(XTextFormat_type(&dst), XTextFormatType_CharFormat);
    XTextFormat_deinit(&src);
    XQ_EQ_STR(XTextCharFormat_fontFamily(&dst), "Serif");
    XQ_EQ_I64(XTextFormat_intProperty(&dst, XTextFormatProperty_FontWeight),
              700);

    /* 空表拷贝：目标必须仍是活空格式（旧实现直接 return ⇒ 无属性表死壳
     * ⇒ 后续 setProperty 静默丢失） */
    XTextFormat_init(&src, XTextFormatType_CharFormat); /* 零属性 */
    XTextFormat_copy(&dst, &src);
    XQ_CHECK(XTextFormat_equal(&dst, &src));
    XQ_EQ_I64(XTextFormat_propertyCount(&dst), 0);
    XTextFormat_setProperty_int(&dst, XTextFormatProperty_FontWeight, 700);
    XQ_EQ_I64(XTextFormat_propertyCount(&dst), 1);
    XQ_EQ_I64(XTextFormat_intProperty(&dst, XTextFormatProperty_FontWeight),
              700);

    /* 空↔空 merge（内部走 copy 全量接收分支）后同样可写 */
    XTextFormat_init(&e1, XTextFormatType_CharFormat);
    XTextFormat_init(&e2, XTextFormatType_CharFormat);
    XTextFormat_merge(&e1, &e2);
    XQ_EQ_I64(XTextFormat_propertyCount(&e1), 0);
    XTextFormat_setProperty_int(&e1, XTextFormatProperty_FontItalic, 1);
    XQ_EQ_I64(XTextFormat_propertyCount(&e1), 1);
    XTextFormat_deinit(&e1);
    XTextFormat_deinit(&e2);

    /* 空表移动：目标可写、源复位为 Invalid 空壳 */
    XTextFormat_init(&mv, XTextFormatType_CharFormat); /* 零属性 */
    XTextFormat_move(&dst, &mv);
    XQ_EQ_I64(XTextFormat_type(&dst), XTextFormatType_CharFormat);
    XQ_EQ_I64(XTextFormat_propertyCount(&dst), 0);
    XTextFormat_setProperty_int(&dst, XTextFormatProperty_FontWeight, 400);
    XQ_EQ_I64(XTextFormat_propertyCount(&dst), 1);
    XQ_EQ_I64(XTextFormat_type(&mv), XTextFormatType_InvalidFormat);
    XQ_CHECK(!XTextFormat_isValid(&mv));

    /* copy(NULL)：Invalid 空壳仍可写（Qt 默认构造的 QTextFormat 同款：
     * InvalidFormat 照样能 setProperty） */
    XTextFormat_copy(&dst, NULL);
    XQ_EQ_I64(XTextFormat_type(&dst), XTextFormatType_InvalidFormat);
    XQ_CHECK(XTextFormat_isEmpty(&dst));
    XTextFormat_setProperty_int(&dst, XTextFormatProperty_FontWeight, 400);
    XQ_EQ_I64(XTextFormat_propertyCount(&dst), 1);

    XTextFormat_deinit(&dst);
    XTextFormat_deinit(&src);
    XTextFormat_deinit(&mv);
}

/* ==================== XTextEdit 两参 inputMethodQuery(query, argument) ====================
 * B9/texteditime：矩阵 textinput 族最后一条可翻正未实现。XTextEdit 在 HEAD
 * 已有 XTextEdit_inputMethodQuery_2 转发内嵌 XPlainTextEdit 双参实现（B8
 * 落地），本用例把 Qt 6.8.0 offscreen 探针真值逐项锁到 XTextEdit 入口。
 *
 * 取证：
 * - Qt 原文 qtextedit.cpp:1813-1868（两参重载：ImEnabled=isEnabled&&!isReadOnly、
 *   ImHints/ImInputItemClipRectangle 走 QWidget、default 把 argument 平移滚动
 *   偏移交控制层、结果平移回来）；qwidget.cpp:9962-9973 基类默认；
 * - 本机 Qt 6.8.0 offscreen 探针（/tmp/imeprobe/probe2.cpp，QTextEdit）：
 *   ImEnabled(bool)=true 可编辑 / false 只读 / false 禁用；
 *   ImHints(int)=1024（ImhMultiLine=0x400）；
 *   ImCursorRectangle(QRectF)=1x18 竖直非零；
 *   ImAbsolutePosition(arg=int 3)=0（Qt 控制层只把 QPointF/QRectF 当位置点，
 *   int 参数走「文档位置」在光标位置口径下仍读当前光标；X 侧以 Int32 直取
 *   文档绝对位置，见 XPlainTextEdit_inputMethodQuery_2/xpe_variantDocPos）。
 */
#if XINPUTMETHOD_ON

/** @brief 从 Bool XVariant 取 bool（尺寸/类型不符保持初值）。 */
static void xtime_readBool(const XVariant* v, bool* out)
{
    if (v && XVariant_type((XVariant*)v) == XVariantType_Bool &&
        XVariant_dataSize((XVariant*)v) == sizeof(bool) && XVariant_data((XVariant*)v))
        XMemcpy(out, XVariant_data((XVariant*)v), sizeof(bool));
}

/** @brief 从 Int32 XVariant 取 int32_t。 */
static void xtime_readI32(const XVariant* v, int32_t* out)
{
    if (v && XVariant_type((XVariant*)v) == XVariantType_Int32 &&
        XVariant_dataSize((XVariant*)v) == sizeof(int32_t) && XVariant_data((XVariant*)v))
        XMemcpy(out, XVariant_data((XVariant*)v), sizeof(int32_t));
}

XQ_TEST(XTextEdit, imeQueryTwoArgShapeMatchesQt)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XVariant* var;
    XVariant* arg;
    XRectF rectF;
    bool enabled = false;
    int32_t hints = 0;
    int32_t docPos = 3;
    XQ_REQUIRE(te != NULL);
    XTextEdit_setPlainText(te, "hello");

    /* ① ImEnabled（两参无 argument）= Bool true（可编辑，Qt 探针 true）。 */
    var = XTextEdit_inputMethodQuery_2(
        te, (int)XInputMethodQuery_ImEnabled, NULL);
    XQ_CHECK_PTR(var);
    if (var) {
        XQ_EQ_I64(XVariant_type(var), XVariantType_Bool);
        enabled = false;
        xtime_readBool(var, &enabled);
        XQ_CHECK(enabled);
        XClassDelete((XClass*)var);
    }

    /* ① ImHints（两参无 argument）= Int32 0x400（MultiLine，Qt 探针 1024）。 */
    var = XTextEdit_inputMethodQuery_2(
        te, (int)XInputMethodQuery_ImHints, NULL);
    XQ_CHECK_PTR(var);
    if (var) {
        XQ_EQ_I64(XVariant_type(var), XVariantType_Int32);
        hints = 0;
        xtime_readI32(var, &hints);
        XQ_EQ_I64(hints, 0x400);
        XClassDelete((XClass*)var);
    }

    /* ② ImCursorRectangle：User/XRectF，宽高>0 且高>=宽（竖直文本光标，
       Qt 探针 QRectF 1x18）。 */
    XMemset(&rectF, 0, sizeof(rectF));
    var = XTextEdit_inputMethodQuery_2(
        te, (int)XInputMethodQuery_ImCursorRectangle, NULL);
    XQ_CHECK_PTR(var);
    if (var) {
        XQ_EQ_I64(XVariant_type(var), XVariantType_User);
        XQ_EQ_I64(XVariant_dataSize(var), sizeof(XRectF));
        if (XVariant_dataSize(var) == sizeof(XRectF) && XVariant_data(var))
            XMemcpy(&rectF, XVariant_data(var), sizeof(rectF));
        XQ_CHECK_MSG(rectF.width > 0.0f && rectF.height > 0.0f,
                     "XTextEdit 光标矩形应非零（got %.1fx%.1f）",
                     rectF.width, rectF.height);
        XQ_CHECK_MSG(rectF.height >= rectF.width,
                     "XTextEdit 文本光标应竖直（h>=w，got %.1fx%.1f）",
                     rectF.width, rectF.height);
        XClassDelete((XClass*)var);
    }

    /* ③ 一参虚槽不回归：XWidget_inputMethodQuery_base 经虚槽分派到与两参
       无参相同实现，ImEnabled/ImHints/ImCursorRectangle 三者同值。 */
    {
        XVariant* one;
        XVariant* two;
        bool b1 = false, b2 = false;
        int32_t i1 = 0, i2 = 0;
        XRectF r1, r2;
        XMemset(&r1, 0, sizeof(r1));
        XMemset(&r2, 0, sizeof(r2));

        one = XWidget_inputMethodQuery_base(
            (const XWidget*)te, XInputMethodQuery_ImEnabled);
        two = XTextEdit_inputMethodQuery_2(
            te, (int)XInputMethodQuery_ImEnabled, NULL);
        xtime_readBool(one, &b1);
        xtime_readBool(two, &b2);
        XQ_CHECK_PTR(one);
        XQ_CHECK_PTR(two);
        XQ_CHECK(b1 == b2 && b1);
        if (one) XClassDelete((XClass*)one);
        if (two) XClassDelete((XClass*)two);

        one = XWidget_inputMethodQuery_base(
            (const XWidget*)te, XInputMethodQuery_ImHints);
        two = XTextEdit_inputMethodQuery_2(
            te, (int)XInputMethodQuery_ImHints, NULL);
        xtime_readI32(one, &i1);
        xtime_readI32(two, &i2);
        XQ_EQ_I64(i1, i2);
        XQ_EQ_I64(i1, 0x400);
        if (one) XClassDelete((XClass*)one);
        if (two) XClassDelete((XClass*)two);

        one = XWidget_inputMethodQuery_base(
            (const XWidget*)te, XInputMethodQuery_ImCursorRectangle);
        two = XTextEdit_inputMethodQuery_2(
            te, (int)XInputMethodQuery_ImCursorRectangle, NULL);
        if (one && XVariant_dataSize(one) == sizeof(r1) && XVariant_data(one))
            XMemcpy(&r1, XVariant_data(one), sizeof(r1));
        if (two && XVariant_dataSize(two) == sizeof(r2) && XVariant_data(two))
            XMemcpy(&r2, XVariant_data(two), sizeof(r2));
        XQ_CHECK(r1.width == r2.width && r1.height == r2.height &&
                 r1.x == r2.x && r1.y == r2.y);
        if (one) XClassDelete((XClass*)one);
        if (two) XClassDelete((XClass*)two);
    }

    /* ④ argument 真消费：ImAbsolutePosition 带 Int32 参数（文档绝对位置）
       ⇒ 回该位置值；不带参数 ⇒ 回当前光标位置（0）——带参与不带参不同。 */
    arg = XVariant_create(&docPos, sizeof(docPos), XVariantType_Int32);
    XQ_REQUIRE(arg != NULL);
    var = XTextEdit_inputMethodQuery_2(
        te, (int)XInputMethodQuery_ImAbsolutePosition, arg);
    XQ_CHECK_PTR(var);
    if (var) {
        XQ_EQ_I64(XVariant_toInt32(var), 3);
        XClassDelete((XClass*)var);
    }
    var = XTextEdit_inputMethodQuery_2(
        te, (int)XInputMethodQuery_ImAbsolutePosition, NULL);
    XQ_CHECK_PTR(var);
    if (var) {
        XQ_EQ_I64(XVariant_toInt32(var), 0);
        XClassDelete((XClass*)var);
    }
    /* ImCursorPosition 带 Int32 位置参数：回该位置的列（"hello" 位置 3 ⇒ 列3）。 */
    var = XTextEdit_inputMethodQuery_2(
        te, (int)XInputMethodQuery_ImCursorPosition, arg);
    XQ_CHECK_PTR(var);
    if (var) {
        XQ_EQ_I64(XVariant_toInt32(var), 3);
        XClassDelete((XClass*)var);
    }
    XClassDelete((XClass*)arg);

    /* ⑤ 只读态 ImEnabled 翻 false（Qt 探针 setReadOnly(true) → false）。 */
    XTextEdit_setReadOnly(te, true);
    var = XTextEdit_inputMethodQuery_2(
        te, (int)XInputMethodQuery_ImEnabled, NULL);
    XQ_CHECK_PTR(var);
    if (var) {
        enabled = true;
        xtime_readBool(var, &enabled);
        XQ_CHECK(!enabled);
        XClassDelete((XClass*)var);
    }
    XTextEdit_setReadOnly(te, false);

    /* ⑥ 禁用态 ImEnabled 翻 false（Qt 探针 setEnabled(false) → false；
       QTextEdit::inputMethodQuery 两参 ImEnabled = isEnabled && !isReadOnly）。 */
    XWidget_setEnabled((XWidget*)te, false);
    var = XTextEdit_inputMethodQuery_2(
        te, (int)XInputMethodQuery_ImEnabled, NULL);
    XQ_CHECK_PTR(var);
    if (var) {
        enabled = true;
        xtime_readBool(var, &enabled);
        XQ_CHECK_MSG(!enabled, "禁用态 ImEnabled 应翻 false（Qt 探针同向）");
        XClassDelete((XClass*)var);
    }
    XWidget_setEnabled((XWidget*)te, true);

    XClassDelete((XClass*)te);
}

#endif /* XINPUTMETHOD_ON */

#endif /* XGUI_ON && XTEXTDOCUMENT_ON */
