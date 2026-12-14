/**
 * @file       XFontComboBoxAlignTest.c
 * @brief      XFontComboBox × Qt 6.8 QFontComboBox 对齐契约测试。
 * @details    对齐依据：
 *             - 头文件 /opt/Qt/6.8.3/gcc_64/include/QtWidgets/qfontcombobox.h
 *               （writingSystem/setWritingSystem、FontFilter 位标志
 *               AllFonts=0/ScalableFonts=1/NonScalableFonts=2/
 *               MonospacedFonts=4/ProportionalFonts=8、fontFilters、
 *               currentFont/setCurrentFont、sizeHint override、
 *               sampleTextForSystem/ForFont 与 setDisplayFont/displayFont、
 *               currentFontChanged 信号）；
 *             - Qt 6.8.3 源码 qfontcombobox.cpp：
 *               构造 setEditable(true)（:403）、
 *               sizeHint = QComboBox::sizeHint 且宽度强制为
 *               `fontMetrics().horizontalAdvance('m') * 14`（:544-550，
 *               即宽度**不随最长字体族名变化**）、
 *               currentChanged 槽按族名去重后发 currentFontChanged
 *               （:352-360）、setWritingSystem/setFontFilters 触发
 *               updateModel 重建族列表（:434-511 / updateModel:307-370）、
 *               弹层宽 = min(width()*5/3, 屏宽)（:526-537）；
 *             - 本机 Qt 6.8.0 + offscreen 探针实测：
 *               fonts: setFontFilters(MonospacedFonts) 后 count 276→8、
 *               currentIndex 回到 0 且发 currentFontChanged；
 *               setWritingSystem(SimplifiedChinese) 后 count 276→33；
 *               setCurrentFont(QFont("dejavu serif")) 按大小写不敏感选中
 *               "DejaVu Serif"（大小写归一发生在 QFontInfo 解析层；
 *               条目比对 `family == fi.family()`/startsWith 缺省
 *               CaseSensitive，qfontcombobox.cpp:321）；未知族名经
 *               QFontInfo 解析成缺省族；
 *               updateModel 以 QFontInfo 解析族逐条比 `family == fi.family()
 *               || family.startsWith(fi.family()+" [")`（:306/:321）：解析族
 *               来自平台真实匹配（fontconfig FcFontMatch / GDI face），故未知
 *               族名选中**真实缺省族**（本机=思源黑体，非首项）；offset 初值 0
 *               且逐条覆盖（:305/:322），列表非空即 setCurrentIndex(offset)
 *               （:347）——一条都不匹才落首项 0；空列表走 :341-345 只清
 *               currentFont、不动索引；foundry 形态 "族 [foundry]" 走前缀比；
 *               displayFont(family) 已登记返回登记字体、未登记返回
 *               engaged 缺省 QFont（qfontcombobox.cpp:617-620 的
 *               `QHash::value(family, {})`；6.8.3 探针 has_value=1）；
 *               sampleText
 *               ForSystem/ForFont 未设置返回空 QString（:571-575 /
 *               :595-599）；弹层在族名后拼样例（:256-265，分隔两空格
 *               :258），两级自定义为空（isEmpty）时回退内建逐系统样例
 *               writingSystemSample（:260 + qfontdatabase.cpp:2068-2143，
 *               Any/Symbol=AaBbzZ、Latin=AaÀáZz、…；系统为 Any 时取 Any
 *               的样例）；字体组合框 120 宽弹层 200（普通组合框 120）。
 *             - 已知差异（gaps）：scalable 以 face 种类为等价探测；
 *               fixedPitch 走平台元数据（Linux fontconfig FC_SPACING /
 *               Windows GDI TMPF_FIXED_PITCH，即 QFontDatabase::isFixedPitch
 *               同源），平台无元数据时回落 'i'/'W' 度量探测。
 *             - 书写系统枚举已对齐 Qt 全集 0..33（qfontdatabase.h:22-63）。
 *             - 环境口径：族列表来自 XPlatformFontDatabase（Linux 上是
 *               fontconfig 的全系统可缩放族），而 XFont 的 FT 解析只按
 *               XFONT_EXTERNAL_FT_FONT_DIR/exeDir 找 `<family>.ttf`；系统
 *               族名没有同名文件时全部回退内置点阵 face，故**可缩放**
 *               过滤结果为空（实现按「未知族保守判非轮廓」处理）。
 *               等宽过滤不走 face 解析：XPlatformFontDatabase_isFixedPitch
 *               读 fontconfig FC_SPACING（本机 DejaVu Sans Mono /
 *               Nimbus Mono PS 等 spacing=100 命中），列表非空。
 *               过滤断言写成「结果 == 按同一平台谓词独立复算的族数」，
 *               不硬编码 monoCount>0（系统字体装法的差异不应让用例红）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XCOMBOBOX_ON && XFONTCOMBOBOX_ON

#include "XFontComboBox.h"
#include "XComboBox.h"
#include "XLineEdit.h"
#include "XAbstractItemView.h" /* P3-62：弹层 FontRole 断言。 */
#include "XListView.h"
#include "XWidget.h"
#include "XObject.h"
#include "XVarList.h"
#include "XString.h"
#include "XStringUtils.h" /* XStrcmp/XStrlen（族名大小写用例）。 */
#include "XFont.h"
#include "XFontFace.h" /* XFont_face/XFontFace_kind（过滤器谓词独立复算）。 */
#include "XPlatformFontDatabase.h" /* resolveFamily：族名解析独立复算基准。 */
#include "XPainter.h"
#include "XClass.h"

/* ==================== 信号探针 ==================== */

static int fc_fontChanged = 0; /**< currentFontChanged 次数。 */

static void fc_fontChangedSlot(XObject* sender, XVarList* args)
{
    (void)sender;
    (void)args;
    ++fc_fontChanged;
}

/** @brief 取候选族名里第一个存在于组合框族列表的（族名由平台快照实测）。 */
static const char* fc_firstPresentFamily(XFontComboBox* fc,
                                         const char* const* candidates,
                                         int count)
{
    int i;
    if (!fc || !candidates) return NULL;
    for (i = 0; i < count; ++i) {
        if (candidates[i] &&
            XComboBox_findText_2((XComboBox*)fc, candidates[i]) >= 0)
            return candidates[i];
    }
    return NULL;
}

/* ==================== ① 构造缺省（可编辑）+ 族名选择 ================ */

XQ_TEST(XFontComboBox, defaultsAndFamilySelection)
{
    XFontComboBox* fc = XFontComboBox_create(NULL, 0);
    const char* firstFamily;

    XQ_REQUIRE(fc != NULL);

    /* 构造即 setEditable(true)（qfontcombobox.cpp:403）。 */
    XQ_CHECK(XComboBox_isEditable((XComboBox*)fc));
    XQ_CHECK(XComboBox_lineEdit((XComboBox*)fc) != NULL);

    /* 过滤器/书写系统缺省（qfontcombobox.h 属性缺省）。 */
    XQ_EQ_I64(XFontComboBox_fontFilters(fc),
              XFontComboBoxFilter_AllFonts);
    XQ_EQ_I64(XFontComboBox_writingSystem(fc),
              XFontComboBoxWritingSystem_Any);

    /* 族列表非空（字体库为空时回退默认项），当前项落在 0。 */
    XQ_CHECK(XComboBox_count((XComboBox*)fc) > 0);
    XQ_EQ_I64(XComboBox_currentIndex((XComboBox*)fc), 0);
    firstFamily = XFontComboBox_currentFamily(fc);
    XQ_CHECK_PTR(firstFamily);
    XQ_CHECK(firstFamily[0] != '\0');
    XQ_EQ_STR(firstFamily, XComboBox_itemText_2((XComboBox*)fc, 0));
    /* 可编辑框与当前族名同步（构造时经 setLineEdit 回填）。 */
    XQ_EQ_STR(XLineEdit_text(XComboBox_lineEdit((XComboBox*)fc)),
              firstFamily);

    /* 过滤器：按条件**重建族列表**（Qt updateModel，qfontcombobox.cpp:307）。
     * 本机 Qt 探针：MonospacedFonts 使 count 276→8、currentIndex 回 0。 */
    {
        int allCount = XComboBox_count((XComboBox*)fc);
        XFontComboBox_setFontFilters(fc, (int)XFontComboBoxFilter_MonospacedFonts);
        XQ_EQ_I64(XFontComboBox_fontFilters(fc),
                  (int)XFontComboBoxFilter_MonospacedFonts);
        XQ_CHECK(XComboBox_count((XComboBox*)fc) <= allCount);
        if (XComboBox_count((XComboBox*)fc) > 0)
            XQ_EQ_I64(XComboBox_currentIndex((XComboBox*)fc), 0);
        /* 重建后每条仍是真实族名（当前族名即第 0 条）。 */
        XQ_EQ_STR(XFontComboBox_currentFamily(fc),
                  XComboBox_itemText_2((XComboBox*)fc,
                                       XComboBox_currentIndex((XComboBox*)fc)));
        /* 恢复 AllFonts ⇒ 列表回到全量。 */
        XFontComboBox_setFontFilters(fc, (int)XFontComboBoxFilter_AllFonts);
        XQ_EQ_I64(XComboBox_count((XComboBox*)fc), allCount);
    }
    /* 组合位往返（Monospaced|Scalable）。 */
    XFontComboBox_setFontFilters(
        fc, (int)XFontComboBoxFilter_MonospacedFonts |
                (int)XFontComboBoxFilter_ScalableFonts);
    XQ_EQ_I64(XFontComboBox_fontFilters(fc),
              (int)XFontComboBoxFilter_MonospacedFonts |
                  (int)XFontComboBoxFilter_ScalableFonts);
    XFontComboBox_setFontFilters(fc, (int)XFontComboBoxFilter_AllFonts);
    XFontComboBox_setWritingSystem(
        fc, (int)XFontComboBoxWritingSystem_SimplifiedChinese);
    XQ_EQ_I64(XFontComboBox_writingSystem(fc),
              (int)XFontComboBoxWritingSystem_SimplifiedChinese);
    /* 非法书写系统忽略（头文件契约）：枚举已扩到 Qt 全集 0..33
     * （qfontdatabase.h:22-63），WritingSystemsCount=34 是计数哨兵、
     * 不是可设置系统 ⇒ 用它做非法值（旧用例用 7=Syriac，现已是合法
     * 枚举成员）。 */
    XFontComboBox_setWritingSystem(
        fc, (int)XFontComboBoxWritingSystem_WritingSystemsCount);
    XQ_EQ_I64(XFontComboBox_writingSystem(fc),
              (int)XFontComboBoxWritingSystem_SimplifiedChinese);
    XFontComboBox_setFontFilters(fc, (int)XFontComboBoxFilter_AllFonts);
    XFontComboBox_setWritingSystem(fc,
                                   (int)XFontComboBoxWritingSystem_Any);

    XClassDelete((XClass*)fc);
}

/* ==================== ② sizeHint 宽度固定 14×'m' ==================== */

XQ_TEST(XFontComboBox, sizeHintFixedByMWide)
{
    XFontComboBox* fc = XFontComboBox_create(NULL, 0);
    XSize hintBefore;
    XSize hintAfter;
    XFont font;
    int mWidth;

    XQ_REQUIRE(fc != NULL);
    hintBefore = XWidget_sizeHint_base((XWidget*)fc);
    XQ_CHECK(hintBefore.width > 0);
    XQ_CHECK(hintBefore.height > 0);

    /* Qt：宽度 == fontMetrics().horizontalAdvance('m') * 14。 */
    font = XWidget_font((const XWidget*)fc);
    mWidth = XPainter_textWidth(&font, "m");
    XClassDeinit(&font);
    if (mWidth > 0)
        XQ_EQ_I64(hintBefore.width, mWidth * 14);

    /* 关键行为：加一个超长字体族名，宽度**不变**（Qt 不按最长族名定宽；
     * 旧实现继承组合框的「最长项测宽」，此处会显著变宽）。 */
    XComboBox_addItem_2((XComboBox*)fc,
                        "AVeryLongFontFamilyNameThatWouldExpandTheCombo"
                        "BoxWidthIfItWereContentDriven0123456789");
    hintAfter = XWidget_sizeHint_base((XWidget*)fc);
    XQ_EQ_I64(hintAfter.width, hintBefore.width);
    XQ_CHECK(hintAfter.height >= hintBefore.height);

    XClassDelete((XClass*)fc);
}

/* ==================== ③ currentFontChanged / 样例文本 / 显示字体 ==== */

XQ_TEST(XFontComboBox, currentFontSignalAndSamples)
{
    XFontComboBox* fc = XFontComboBox_create(NULL, 0);
    const char* family1;
    XString* sample;
    int base;

    XQ_REQUIRE(fc != NULL);
    /* 至少两个族名可切换（字体库只报一个族时补一个合成族，保证用例确定）。 */
    if (XComboBox_count((XComboBox*)fc) < 2)
        XComboBox_addItem_2((XComboBox*)fc, "XAlignFallbackFamily");
    XQ_CHECK(XComboBox_count((XComboBox*)fc) >= 2);
    family1 = XComboBox_itemText_2((XComboBox*)fc, 1);

    fc_fontChanged = 0;
    XObject_connect_2((XObject*)fc,
                      (size_t)XFontComboBox_currentFontChanged_signal(
                          fc, NULL),
                      fc_fontChangedSlot);

    /* 换族名 ⇒ currentFontChanged 恰一次（qfontcombobox.cpp:352-360）。 */
    XFontComboBox_setCurrentFamily(fc, family1);
    XQ_EQ_I64(XComboBox_currentIndex((XComboBox*)fc), 1);
    XQ_EQ_STR(XFontComboBox_currentFamily(fc), family1);
    XQ_EQ_I64(fc_fontChanged, 1);

    /* 同族重复 set ⇒ 去重不发（槽内按族名比对）。 */
    XFontComboBox_setCurrentFamily(fc, family1);
    XQ_EQ_I64(fc_fontChanged, 1);

    /* setCurrentFont 为 setCurrentFamily 的 Qt 名别名。 */
    XFontComboBox_setCurrentFont(fc, family1);
    XQ_EQ_I64(fc_fontChanged, 1);

    /* 未命中族名：Qt 的 updateModel 里 offset 初值 0、只在族名比中时改写、
     * 列表非空即无条件 setCurrentIndex(offset)（qfontcombobox.cpp:305 /
     * :322 / :347）⇒ 解析不出任何族时落到首项 0。本库先经平台解析真实族
     * （QFontInfo 等价）再匹配，全不中落首项 0（严格锁见 ③b 解析用例）。
     * 此处只锁较小口径：currentFamily 必须仍是**列表内真实族名**、
     * 不残留未知串。 */
    XFontComboBox_setCurrentFamily(fc, "NoSuchFamily#");
    XQ_CHECK(XComboBox_findText_2((XComboBox*)fc,
                                  XFontComboBox_currentFamily(fc)) >= 0);
    XQ_CHECK(XStrcmp(XFontComboBox_currentFamily(fc), "NoSuchFamily#") != 0);
    XQ_CHECK(XComboBox_currentIndex((XComboBox*)fc) >= 0);

    /* 大小写不敏感命中（Qt：QFontInfo 规范族名大小写；探针
     * setCurrentFont(QFont("dejavu serif")) 选中 "DejaVu Serif"）：
     * 取一个含大写字母的族名，改成全小写再选。 */
    {
        int i;
        int n = XComboBox_count((XComboBox*)fc);
        int target = -1;
        char lower[256];
        for (i = 0; i < n; ++i) {
            const char* txt = XComboBox_itemText_2((XComboBox*)fc, i);
            int hasUpper = 0;
            size_t k;
            if (!txt || !txt[0]) continue;
            for (k = 0; txt[k]; ++k)
                if (txt[k] >= 'A' && txt[k] <= 'Z') { hasUpper = 1; break; }
            if (hasUpper && XStrlen(txt) < sizeof(lower)) { target = i; break; }
        }
        if (target >= 0) {
            const char* txt = XComboBox_itemText_2((XComboBox*)fc, target);
            size_t k;
            for (k = 0; k <= XStrlen(txt); ++k) {
                char c = txt[k];
                if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
                lower[k] = c;
            }
            XFontComboBox_setCurrentFamily(fc, lower);
            XQ_EQ_I64(XComboBox_currentIndex((XComboBox*)fc), target);
            XQ_EQ_STR(XFontComboBox_currentFamily(fc), txt);
        }
    }

    /* Qt 形状的 currentFont 值返回（qfontcombobox.h:44 QFont）：族名与
     * currentFamily 一致。[P1-35] Qt 名主入口即值版（原 _2 后缀让名）。 */
    {
        XFont cur = XFontComboBox_currentFont(fc);
        XQ_CHECK(XFont_family(&cur) != NULL);
        if (XFont_family(&cur))
            XQ_EQ_STR(XFont_family(&cur), XFontComboBox_currentFamily(fc));
        XClassDeinit((XClass*)&cur);
    }

    /* 样例文本（Qt 6.8 口径，qfontcombobox.cpp:595-599 / :571-575）：
     * 未设置返回空串（`QHash::value` 缺省 QString），**不回退族名**；
     * UTF-8 借用入口归一为 ""（非 NULL），XString 版返回可释放的空对象。 */
    XQ_EQ_STR(XFontComboBox_sampleTextForFont_2(fc, "SampleFamily"), "");
    XQ_EQ_STR(XFontComboBox_sampleTextForSystem_2(
                  fc, (int)XFontComboBoxWritingSystem_Latin), "");
    sample = XFontComboBox_sampleTextForFont(fc, "SampleFamily");
    XQ_CHECK_PTR(sample);
    /* 空串对象：XString_toUtf8 对空串早退返回 NULL（内码缓冲既有语义）。 */
    if (sample) XQ_CHECK(XString_toUtf8(sample) == NULL);
    if (sample) XClassDelete((XClass*)sample);
    /* 自定义后回读；UTF-8 借用入口同值。 */
    XFontComboBox_setSampleTextForFont(fc, "SampleFamily", "Abc 字体");
    sample = XFontComboBox_sampleTextForFont(fc, "SampleFamily");
    XQ_CHECK_PTR(sample);
    if (sample) XQ_EQ_STR(XString_toUtf8(sample), "Abc 字体");
    if (sample) XClassDelete((XClass*)sample);
    XQ_EQ_STR(XFontComboBox_sampleTextForFont_2(fc, "SampleFamily"),
              "Abc 字体");
    /* NULL 移除 ⇒ 回到空串（Qt 无删除接口，本库扩展语义）。 */
    XFontComboBox_setSampleTextForFont(fc, "SampleFamily", NULL);
    XQ_EQ_STR(XFontComboBox_sampleTextForFont_2(fc, "SampleFamily"), "");
    /* 参数非法返回 NULL（与「未设置」区分）。 */
    XQ_CHECK(XFontComboBox_sampleTextForFont(fc, NULL) == NULL);
    XQ_CHECK(XFontComboBox_sampleTextForSystem(fc, -1) == NULL);

    /* 书写系统样例：未采样为空串；登记后回读；NULL 移除回空串。 */
    sample = XFontComboBox_sampleTextForSystem(
        fc, (int)XFontComboBoxWritingSystem_Latin);
    XQ_CHECK_PTR(sample);
    if (sample) XQ_CHECK(XString_toUtf8(sample) == NULL);
    if (sample) XClassDelete((XClass*)sample);
    XFontComboBox_setSampleTextForSystem(
        fc, (int)XFontComboBoxWritingSystem_Latin, "Latin 样例");
    XQ_EQ_STR(XFontComboBox_sampleTextForSystem_2(
                  fc, (int)XFontComboBoxWritingSystem_Latin),
              "Latin 样例");
    XFontComboBox_setSampleTextForSystem(
        fc, (int)XFontComboBoxWritingSystem_Latin, NULL);
    XQ_EQ_STR(XFontComboBox_sampleTextForSystem_2(
                  fc, (int)XFontComboBoxWritingSystem_Latin), "");

    /* 显示字体的「不改当前项、不发信号」基准（逐族用例在此之后断言；
     * 前面的未命中/大小写用例可能合法改变当前族，故先取基准）。 */
    base = XComboBox_currentIndex((XComboBox*)fc);

    /* 逐族显示字体（qfontcombobox.h:53-54 setDisplayFont(family,font) /
     * optional<QFont> displayFont(family)）：登记族返回登记字体，
     * 未登记族返回 engaged 的缺省 QFont（qfontcombobox.cpp:617-620 的
     * `QHash::value(family, {})`，6.8.3 探针 has_value=1）；空族名 ""
     * 同样是未登记键；仅 NULL 指针按 C 入参校验返回 false。
     * [P2-52/53] 单值版已删（Qt 6.8 只有逐族版，单值状态无消费者），
     * 此处原「单值往返」用例随之改为逐族往返覆盖（深拷贝/不改当前项/
     * 不发信号的契约在下方逐族断言中继续成立）；[P1-36/37] 逐族版即
     * Qt 名主入口（原 _2 后缀让名）。 */
    {
        XFont df;
        XFont got;
        int changesBefore = fc_fontChanged;
        XFont_init(&df);
        XFont_setFamily(&df, "XAlignPerFamily");
        XFont_setPointSize(&df, 23);
        XFontComboBox_setDisplayFont(fc, "XAlignPerFamily", &df);
        XQ_CHECK(XFontComboBox_displayFont(fc, "XAlignPerFamily", &got));
        XQ_EQ_I64(XFont_pointSize(&got), 23);
        if (XFont_family(&got))
            XQ_EQ_STR(XFont_family(&got), "XAlignPerFamily");
        XClassDeinit(&got);
        /* 登记显示字体不改当前项、不发 currentFontChanged（P2-52 前置
         * 用例断言的同款契约，迁到逐族入口继续覆盖）。 */
        XQ_EQ_I64(XComboBox_currentIndex((XComboBox*)fc), base);
        XQ_EQ_I64(fc_fontChanged, changesBefore);
        /* 未登记族：Qt 原文 `return d->displayFontForFontFamily.value(
         * fontFamily, {});`（qfontcombobox.cpp:617-620）——QHash 缺省值是
         * 缺省构造 QFont，隐式转 engaged optional ⇒ **有值**（不是
         * std::nullopt）。Qt 6.8.3 本机 offscreen 探针实测
         * `displayFont("NoSuchFamilyXYZ").has_value == 1`、返回字体
         * family="Sans Serif"、pointSizeF=9。C 侧锁：返回 true + 缺省
         * 字体（族名不是请求的未知名）。 */
        XFont_init(&got);
        XQ_CHECK(XFontComboBox_displayFont(fc, "XAlignOtherFamily", &got));
        if (XFont_family(&got))
            XQ_CHECK(XStrcmp(XFont_family(&got), "XAlignOtherFamily") != 0);
        XClassDeinit(&got);
        /* 空族名（""）是 Qt 的同一查询键 ⇒ 未登记返回 engaged 缺省
         * QFont（6.8.3 探针 has_value=1），不是空 optional。 */
        XFont_init(&got);
        XQ_CHECK(XFontComboBox_displayFont(fc, "", &got));
        XQ_CHECK(XFont_family(&got) != NULL);
        XClassDeinit(&got);
        /* NULL 指针：C 入参校验（无 QString 对应物）⇒ false。 */
        XQ_CHECK(!XFontComboBox_displayFont(fc, NULL, NULL));
        XClassDeinit(&df);
    }

    XClassDelete((XClass*)fc);
}

/* ====== ③b setCurrentFont 的 QFontInfo 族名解析 + foundry 子串匹配 ====== */
/* Qt 6.8.3 依据（qfontcombobox.cpp QFontComboBoxPrivate::updateModel）：
 *     int offset = 0;                  // :305 初值 0
 *     QFontInfo fi(currentFont);       // :306 真实解析族
 *     for (family : list) { ...; result += family;
 *         if (family == fi.family() || family.startsWith(fi.family()+" ["))
 *             offset = result.size()-1;  // :321-322 逐条覆盖
 *     }
 *     if (result.isEmpty()) { ... } else q->setCurrentIndex(offset); // :341-347
 * ⇒ 请求族经 QFontInfo 解析成真实族（未知族→应用缺省族），按精确/foundry
 *   前缀匹配置 offset；一条都不匹才落首项 0；空列表不动索引。
 * 本锁验证：① 未知族解析到平台真实族（非近似、非首项）；② foundry 子串
 *   "族 [foundry]" 前缀命中；③ 解析失败仍收敛到列表内真实族。 */
XQ_TEST(XFontComboBox, setCurrentFontResolvesFamilyAndFoundry)
{
    XFontComboBox* fc = XFontComboBox_create(NULL, 0);
    XFont wfont;
    char resolvedFamily[256];
    char family1Text[256];
    char foundryText[300];
    int resolvedIndex;
    int changedBase;

    XQ_REQUIRE(fc != NULL);
    if (XComboBox_count((XComboBox*)fc) < 2)
        XComboBox_addItem_2((XComboBox*)fc, "XAlignFallbackFamilyB");
    XQ_REQUIRE(XComboBox_count((XComboBox*)fc) >= 2);
    family1Text[0] = '\0';
    XStrncpy(family1Text, XComboBox_itemText_2((XComboBox*)fc, 1),
             sizeof(family1Text) - 1);
    XQ_REQUIRE(family1Text[0] != '\0');

    /* 控件字体族 = 列表里必然没有的名字，堵住「控件字体族近似」提前命中。 */
    XFont_init(&wfont);
    XFont_setFamily(&wfont, "XAlignAbsentWidgetFont#42");
    XWidget_setFont((XWidget*)fc, &wfont);
    XClassDeinit((XClass*)&wfont);

    fc_fontChanged = 0;
    XObject_connect_2((XObject*)fc,
                      (size_t)XFontComboBox_currentFontChanged_signal(
                          fc, NULL),
                      fc_fontChangedSlot);

    /* 未知族必须先选中列表内 1（离开首项），再看解析结果。 */
    XFontComboBox_setCurrentFamily(fc, family1Text);
    XQ_EQ_I64(XComboBox_currentIndex((XComboBox*)fc), 1);
    changedBase = fc_fontChanged;

    /* ① 未知族经平台解析（fontconfig FcFontMatch / GDI face）收敛到真实族。
     * currentFamily 必须是平台解析出的、列表内存在的真实族名，不能是请求
     * 原文、也不能滞留原索引。解析值由 XPlatformFontDatabase 同源取得。 */
    resolvedFamily[0] = '\0';
    if (XPlatformFontDatabase_resolveFamily("XAlignNoSuchFamily#2026",
                                            resolvedFamily,
                                            sizeof(resolvedFamily)) &&
        resolvedFamily[0])
    {
        resolvedIndex = XComboBox_findText_2((XComboBox*)fc, resolvedFamily);
        XQ_CHECK_MSG(resolvedIndex >= 0,
                     "平台解析族 '%s' 必须在列表内", resolvedFamily);
        if (resolvedIndex >= 0) {
            XFontComboBox_setCurrentFamily(fc, "XAlignNoSuchFamily#2026");
            XQ_EQ_I64(XComboBox_currentIndex((XComboBox*)fc), resolvedIndex);
            XQ_EQ_STR(XFontComboBox_currentFamily(fc), resolvedFamily);
            /* 索引 1→解析族换族 ⇒ currentFontChanged 恰一次。 */
            XQ_EQ_I64(fc_fontChanged, changedBase + 1);
            /* 同族重复 set ⇒ 零信号（解析后同值去重）。 */
            XFontComboBox_setCurrentFamily(fc, "XAlignNoSuchFamily#2026");
            XQ_EQ_I64(fc_fontChanged, changedBase + 1);
        }
    } else {
        /* 平台无解析能力（嵌入式档）：Qt 语义退化为「查不到落首项 0」，
         * 只锁不变量——currentFamily 是列表内真实族、不残留请求原文。 */
        XFontComboBox_setCurrentFamily(fc, "XAlignNoSuchFamily#2026");
        XQ_CHECK(XComboBox_findText_2((XComboBox*)fc,
                                      XFontComboBox_currentFamily(fc)) >= 0);
        XQ_CHECK(XStrcmp(XFontComboBox_currentFamily(fc),
                         "XAlignNoSuchFamily#2026") != 0);
    }

    /* ② foundry 子串：手动加入 "真实族 [Foundry]" 条目（Qt initFontDef 的
     * qfontdatabase.cpp:478-479 形态），请求族名经解析后应命中该条目的
     * startsWith(解析族 + " [")；Qt 逐条覆盖 offset，末次命中为准。 */
    if (resolvedFamily[0]) {
        XStrncpy(foundryText, resolvedFamily, sizeof(foundryText) - 1);
        XStrncat(foundryText, " [XAlignFoundry]",
                 sizeof(foundryText) - XStrlen(foundryText) - 1);
        XComboBox_addItem_2((XComboBox*)fc, foundryText);
        /* 请求族原文走平台解析得到同一真实族 ⇒ foundry 条目命中。 */
        XFontComboBox_setCurrentFamily(fc, "XAlignNoSuchFamily#2026");
        XQ_EQ_I64(XComboBox_currentIndex((XComboBox*)fc),
                  XComboBox_count((XComboBox*)fc) - 1);
        XQ_EQ_STR(XFontComboBox_currentFamily(fc), foundryText);

        /* ②b [2026-12-10 翻正] 解析族与请求族不同时，命中只按解析族：
         * Qt updateModel 只拿 fi.family() 比对（qfontcombobox.cpp:306/
         * :321），请求族原文不参与同一扫描。可观测差：把请求族原文作为
         * 条目追加到解析族条目之后——若请求族原文参与比对（旧行为），
         * 按末次命中为准会落到该末尾条目；Qt 行为落在解析族的末次命中
         * 条目（foundry 条目）。 */
        XComboBox_insertItem_2((XComboBox*)fc, XComboBox_count((XComboBox*)fc),
                               "XAlignNoSuchFamily#2026");
        XFontComboBox_setCurrentFamily(fc, "XAlignNoSuchFamily#2026");
        XQ_EQ_I64(XComboBox_currentIndex((XComboBox*)fc),
                  XComboBox_findText_2((XComboBox*)fc, foundryText));
        XQ_CHECK_MSG(XComboBox_currentIndex((XComboBox*)fc) !=
                         XComboBox_count((XComboBox*)fc) - 1,
                     "请求族原文条目(%d) 不得额外命中, 命中=%d",
                     XComboBox_count((XComboBox*)fc) - 1,
                     XComboBox_currentIndex((XComboBox*)fc));
        XQ_EQ_STR(XFontComboBox_currentFamily(fc), foundryText);
        /* 移除请求族原文条目，还原列表再进 ③。 */
        XComboBox_removeItem((XComboBox*)fc,
                             XComboBox_count((XComboBox*)fc) - 1);
    }

    /* ③ Qt 名入口（setCurrentFont → setCurrentFamily）同款解析。 */
    XFontComboBox_setCurrentFamily(fc, family1Text);
    XQ_EQ_I64(XComboBox_currentIndex((XComboBox*)fc), 1);
    XFontComboBox_setCurrentFont(fc, "XAlignNoOtherFamily#7");
    XQ_CHECK(XComboBox_findText_2((XComboBox*)fc,
                                  XFontComboBox_currentFamily(fc)) >= 0);
    XQ_CHECK(XStrcmp(XFontComboBox_currentFamily(fc),
                     "XAlignNoOtherFamily#7") != 0);

    /* 空列表：Qt result.isEmpty() 分支（qfontcombobox.cpp:341-345）——
     * 不调 setCurrentIndex，且记忆字体非缺省时收敛 currentFont=QFont()
     * 并显式发一次 currentFontChanged；空模型下 setCurrentFont 外层闸
     * `font != d->currentFont`（:508）恒过 ⇒ 每次非空族名调用都发一次、
     * 无去重（:511 二次发射闸恒假）。本库同形：索引停 -1、不臆造条目，
     * 每次调用恰发一次空族名载荷。 */
    XComboBox_clear((XComboBox*)fc);
    XQ_EQ_I64(XComboBox_count((XComboBox*)fc), 0);
    XQ_EQ_I64(XComboBox_currentIndex((XComboBox*)fc), -1);
    changedBase = fc_fontChanged;
    XFontComboBox_setCurrentFamily(fc, "XAlignNoSuchFamily#2026");
    XQ_EQ_I64(XComboBox_currentIndex((XComboBox*)fc), -1);
    XQ_EQ_I64(XComboBox_count((XComboBox*)fc), 0);
    /* 空列表首次 set：记忆收敛为缺省 ⇒ 发一次空族名。 */
    XQ_EQ_I64(fc_fontChanged, changedBase + 1);
    /* 空列表重复 set：Qt 外层闸对「非空族名 vs 缺省 currentFont」恒过
     * ⇒ 每次调用各发一次（无命中路径的同值去重）。 */
    XFontComboBox_setCurrentFamily(fc, "XAlignNoSuchFamily#2026");
    XQ_EQ_I64(fc_fontChanged, changedBase + 2);
    /* 空族名入参：Qt 的 QFont() 请求在空模型上外层闸不过 ⇒ 零发射。 */
    XFontComboBox_setCurrentFamily(fc, "");
    XQ_EQ_I64(fc_fontChanged, changedBase + 2);

    XClassDelete((XClass*)fc);
}

/* ====== ③c 解析成功档的族名比对区分大小写（Qt QString 缺省） ====== */
/**
 * @brief 解析成功档按 Qt `family == fi.family() || family.startsWith(
 *        fi.family() + " [")` 的**区分大小写**语义比对。
 * @details Qt 6.8 qfontcombobox.cpp:321 的两个判据是 `QString::operator==`
 *          与 `QString::startsWith`，缺省均为 `Qt::CaseSensitive`
 *          （QString==QString：qstring.h:773-774 comparesEqual →
 *          qstring.cpp:1393-1397 equalStrings 逐码元精确比；startsWith：
 *          qstring.h:422 `cs = Qt::CaseSensitive`）——大小写归一由
 *          QFontInfo 解析负责（`fi.family()` 恒为平台规范名）。旧实现
 *          解析成功档也走 XStrncasecmp ⇒ 逐字节只差大小写的条目会被误
 *          命中，且按 Qt「末次命中覆盖 offset」（:321-322）落到**靠后的
 *          变体条目**。
 *          判别构造：取列表内真实族，经平台解析出规范名 resolved；把
 *          resolved 的全小写变体**追加到列表末尾**——旧行为末次命中该
 *          末尾条目（索引 = 末项），Qt 语义只命中大小写完全一致的规范
 *          条目。解析失败/无解析能力的构建走回退档（既有大小写不敏感
 *          形状），不属本锁，直接跳过。
 */
XQ_TEST(XFontComboBox, setCurrentFontResolvedMatchCaseSensitive)
{
    XFontComboBox* fc = XFontComboBox_create(NULL, 0);
    char request[256];
    char resolved[256];
    char lower[256];
    const char* text;
    int resolvedIdx;
    int appendedIdx;
    int expectIdx;
    int n;
    int i;
    size_t k;
    size_t len;
    int foundRequest = 0;

    XQ_REQUIRE(fc != NULL);
    n = XComboBox_count((XComboBox*)fc);
    XQ_REQUIRE(n > 0);

    /* 选一个「解析结果 == 条目原文且含 ASCII 大写字母」的真实族作请求：
     * 只有这种族才能构成「规范名 vs 全小写变体」的判别对。解析失败/无
     * 解析能力的构建（回退档）找不到候选 -> 跳过，不属本锁。 */
    request[0] = '\0';
    for (i = 0; i < n; ++i) {
        int upper = 0;
        text = XComboBox_itemText_2((XComboBox*)fc, i);
        if (!text || !text[0] || XStrlen(text) >= sizeof(request)) continue;
        resolved[0] = '\0';
        if (!XPlatformFontDatabase_resolveFamily(text, resolved,
                                                 sizeof(resolved)) ||
            !resolved[0])
            continue;
        if (XStrcmp(text, resolved) != 0) continue;
        for (k = 0; resolved[k]; ++k) {
            if (resolved[k] >= 'A' && resolved[k] <= 'Z') {
                upper = 1;
                break;
            }
        }
        if (!upper) continue;
        XStrncpy(request, text, sizeof(request) - 1);
        foundRequest = 1;
        break;
    }
    if (!foundRequest) {
        XClassDelete((XClass*)fc);
        return;
    }
    len = XStrlen(resolved);
    for (k = 0; k < len; ++k) {
        char c = resolved[k];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        lower[k] = c;
    }
    lower[len] = '\0';

    /* 规范名必在列表内（候选即条目原文）。 */
    resolvedIdx = XComboBox_findText_2((XComboBox*)fc, resolved);
    XQ_CHECK_MSG(resolvedIdx >= 0, "规范名 '%s' 必在列表内", resolved);
    if (resolvedIdx < 0) {
        XClassDelete((XClass*)fc);
        return;
    }
    /* 末尾追加全小写变体：旧实现（解析成功档也大小写不敏感）的末次
     * 命中点；Qt 语义不得命中。 */
    appendedIdx = XComboBox_count((XComboBox*)fc);
    XComboBox_addItem_2((XComboBox*)fc, lower);
    XQ_REQUIRE(appendedIdx == XComboBox_count((XComboBox*)fc) - 1);
    XQ_EQ_STR(XComboBox_itemText_2((XComboBox*)fc, appendedIdx), lower);

    /* Qt updateModel 口径独立复算期望索引（末次**区分大小写**命中）。 */
    expectIdx = -1;
    n = XComboBox_count((XComboBox*)fc);
    for (i = 0; i < n; ++i) {
        size_t tl;
        text = XComboBox_itemText_2((XComboBox*)fc, i);
        if (!text) continue;
        tl = XStrlen(text);
        if (tl < len || XStrncmp(text, resolved, len) != 0) continue;
        if (tl == len) {
            expectIdx = i;
            continue;
        }
        if (tl >= len + 2 && text[len] == ' ' && text[len + 1] == '[')
            expectIdx = i;
    }
    XQ_CHECK_MSG(expectIdx >= 0, "规范名 '%s' 应有区分大小写的命中条目",
                 resolved);
    if (expectIdx < 0) {
        XClassDelete((XClass*)fc);
        return;
    }

    /* 请求族经平台解析 -> resolved；解析成功档按逐字节精确比。 */
    XFontComboBox_setCurrentFamily(fc, request);
    XQ_EQ_I64(XComboBox_currentIndex((XComboBox*)fc), expectIdx);
    XQ_CHECK_MSG(XComboBox_currentIndex((XComboBox*)fc) != appendedIdx,
                 "大小写变体条目(%d)不得命中（旧大小写不敏感扫描会末次命中它）",
                 appendedIdx);
    /* 可见族名收敛为规范条目文本（不是小写变体）。 */
    XQ_EQ_STR(XFontComboBox_currentFamily(fc),
              XComboBox_itemText_2((XComboBox*)fc, expectIdx));

    XClassDelete((XClass*)fc);
}

/* ==================== ④ 字体过滤器语义（Qt updateModel 口径） ======= */

XQ_TEST(XFontComboBox, fontFiltersRebuildList)
{
    XFontComboBox* fc = XFontComboBox_create(NULL, 0);
    int allCount;
    int monoCount;
    int propCount;
    int expectMono = 0;
    int expectScalable = 0;
    int i;

    XQ_REQUIRE(fc != NULL);
    allCount = XComboBox_count((XComboBox*)fc);
    XQ_CHECK(allCount > 0);

    /* 先按过滤器契约独立复算全量谓词：等宽 = 平台元数据
     * （XPlatformFontDatabase_isFixedPitch：fontconfig FC_SPACING /
     * GDI TMPF_FIXED_PITCH，无元数据时其内部含 'i'/'W' 度量兜底）；
     * 可缩放 = 可解析成轮廓 face（与实现 xfcb_familyIsScalable 同源，
     * 但不走过滤器内部路径）。等宽谓词不能再用「本机系统族解析不出
     * <family>.ttf ⇒ 全非等宽」的旧口径——元数据不依赖 XFont 的文件
     * 解析，本机真实等宽族（DejaVu Sans Mono 等）会入选。断言
     * **过滤结果 == 独立复算值** 仍是环境无关的契约。 */
    for (i = 0; i < allCount; ++i) {
        XFont f;
        const XFontFace* face;
        const char* family = XComboBox_itemText_2((XComboBox*)fc, i);
        if (!family || !family[0]) continue;
        if (XPlatformFontDatabase_isFixedPitch(family)) ++expectMono;
        XFont_init_ex(&f, family, 12, -1, false);
        face = XFont_face(&f);
        XClassDeinit((XClass*)&f);
        if (face && XFontFace_kind(face) == XFontFace_Outline)
            ++expectScalable;
    }

    XFontComboBox_setFontFilters(fc, (int)XFontComboBoxFilter_MonospacedFonts);
    monoCount = XComboBox_count((XComboBox*)fc);
    XQ_EQ_I64(monoCount, expectMono);
    XQ_CHECK(monoCount <= allCount);
    /* 过滤后每一条都应被平台口径判等宽（这里验证的是「列表真的按条件
     * 筛过」而不是仅存状态；不再用 'i'/'W' 度量复算——系统族名在 XFont
     * 的 FT 目录里没有同名文件，度量值不具判别力）。 */
    for (i = 0; i < monoCount; ++i) {
        const char* family = XComboBox_itemText_2((XComboBox*)fc, i);
        if (!family || !family[0]) continue;
        XQ_CHECK(XPlatformFontDatabase_isFixedPitch(family));
    }

    XFontComboBox_setFontFilters(fc,
                                 (int)XFontComboBoxFilter_ProportionalFonts);
    propCount = XComboBox_count((XComboBox*)fc);
    /* 比例 = 非等宽：与等宽互补，两类之和恰为全量（Qt 的过滤位互斥）。 */
    XQ_EQ_I64(propCount, allCount - expectMono);
    XQ_CHECK(monoCount + propCount == allCount);

    /* 可缩放过滤：结果 == 独立复算的轮廓 face 族数。 */
    XFontComboBox_setFontFilters(fc, (int)XFontComboBoxFilter_ScalableFonts);
    {
        int n = XComboBox_count((XComboBox*)fc);
        XQ_EQ_I64(n, expectScalable);
        XQ_CHECK(n <= allCount);
    }
    /* 不可缩放 = 非轮廓 face：与可缩放互补。 */
    XFontComboBox_setFontFilters(fc, (int)XFontComboBoxFilter_NonScalableFonts);
    XQ_EQ_I64(XComboBox_count((XComboBox*)fc), allCount - expectScalable);

    XFontComboBox_setFontFilters(fc, (int)XFontComboBoxFilter_AllFonts);
    XQ_EQ_I64(XComboBox_count((XComboBox*)fc), allCount);

    /* 弹层宽虚槽：min(宽×5/3, 屏宽)（本机 Qt 探针 120→200；屏宽钳位在
     * 基类弹层定位里做，此处验证 5/3 放大）。 */
    XWidget_setGeometry((XWidget*)fc, 0, 0, 120, 24);
    XQ_EQ_I64(XComboBox_popupWidth_base((XComboBox*)fc), 200);

    XClassDelete((XClass*)fc);
}

/* ====== ④b 等宽过滤走平台元数据（QFontDatabase::isFixedPitch 同源） ==== */
/* Qt 6.8 依据：QFontComboBoxPrivate::updateModel 的 MonospacedFonts 分支调
 * QFontDatabase::isFixedPitch(family, style)（qfontcombobox.cpp:313-318），
 * 后者取平台字体 face 元数据（FT_FACE_FLAG_FIXED_WIDTH），不是拿两个字符
 * 测推进宽。本库对应 XPlatformFontDatabase_isFixedPitch：Linux 读
 * fontconfig 的 FC_SPACING（FC_MONO=100/FC_CHARCELL=110 判等宽，
 * FC_DUAL=90 按 Qt 口径判非等宽），Windows 读 GDI 的 TMPF_FIXED_PITCH
 * （该位**反语义**：置位=非等宽）。
 * 本机实测（2026-12-04，fc-list :spacing=mono）：DejaVu Sans Mono /
 * Nimbus Mono PS / Noto Mono / Courier 10 Pitch 均 spacing=100；
 * DejaVu Sans 无 spacing 属性（走度量兜底 ⇒ 比例）。故取 DejaVu Sans Mono
 * 为已知等宽族、DejaVu Sans 为已知比例族（缺失时按候选表换 Nimbus Mono PS
 * 等，见 fc_firstPresentFamily）。
 * 锁：① 已知等宽族 true；② 已知比例族 false；③ 不存在族 false；
 * ④ MonospacedFonts 过滤后列表含等宽族、不含比例族，且每条都被平台口径
 * 判等宽；⑤ 恢复 AllFonts 后比例族回来。 */
XQ_TEST(XFontComboBox, setFontFiltersUsesPlatformFixedPitchMetadata)
{
    static const char* const kMonoCandidates[] = {
        "DejaVu Sans Mono", "Nimbus Mono PS", "Noto Mono", "Courier 10 Pitch"
    };
    static const char* const kProportionalCandidates[] = {
        "DejaVu Sans", "Liberation Sans", "Noto Sans", "FreeSans"
    };
    XFontComboBox* fc = XFontComboBox_create(NULL, 0);
    const char* monoFamily;
    const char* propFamily;
    int allCount;
    int filteredCount;
    int i;

    XQ_REQUIRE(fc != NULL);
    allCount = XComboBox_count((XComboBox*)fc);
    XQ_CHECK(allCount > 0);

    /* 族是否在系统里由平台快照实测（不依赖外部 fc-list 命令）：候选按
     * 本机实测顺序取第一个存在的；一个都找不到是断言前提不成立。 */
    monoFamily = fc_firstPresentFamily(
        fc, kMonoCandidates,
        (int)(sizeof(kMonoCandidates) / sizeof(kMonoCandidates[0])));
    propFamily = fc_firstPresentFamily(
        fc, kProportionalCandidates,
        (int)(sizeof(kProportionalCandidates) /
              sizeof(kProportionalCandidates[0])));
    XQ_REQUIRE(monoFamily != NULL);
    XQ_REQUIRE(propFamily != NULL);

    /* ① 已知等宽族（本机 fc-list :spacing=mono 命中 DejaVu Sans Mono）。 */
    XQ_CHECK(XPlatformFontDatabase_isFixedPitch(monoFamily));
    /* ② 已知比例族（本机该族无 FC_SPACING 属性 ⇒ 度量兜底判非等宽）。 */
    XQ_CHECK(!XPlatformFontDatabase_isFixedPitch(propFamily));
    /* ③ 不存在的族：fontconfig 会把它替换成缺省族，但替换族的 spacing
     * 不得当成本族属性（Qt 对数据库里不存在的族返回 false）。 */
    XQ_CHECK(!XPlatformFontDatabase_isFixedPitch("XAlignNoSuchFamily#FCB"));
    /* 入参非法（NULL/空串）保守 false。 */
    XQ_CHECK(!XPlatformFontDatabase_isFixedPitch(NULL));
    XQ_CHECK(!XPlatformFontDatabase_isFixedPitch(""));

    /* ④ 等宽过滤：结果非空（本机有真实等宽族），只含等宽族，不含比例族。
     * count 不用硬编码值（系统装字差异不红）；用族存在性 + 逐条谓词锁。 */
    XFontComboBox_setFontFilters(fc, (int)XFontComboBoxFilter_MonospacedFonts);
    filteredCount = XComboBox_count((XComboBox*)fc);
    XQ_CHECK(filteredCount > 0);
    XQ_CHECK(filteredCount <= allCount);
    XQ_CHECK(XComboBox_findText_2((XComboBox*)fc, monoFamily) >= 0);
    XQ_CHECK(XComboBox_findText_2((XComboBox*)fc, propFamily) < 0);
    for (i = 0; i < filteredCount; ++i) {
        const char* family = XComboBox_itemText_2((XComboBox*)fc, i);
        XQ_CHECK_PTR(family);
        if (family && family[0])
            XQ_CHECK(XPlatformFontDatabase_isFixedPitch(family));
    }

    /* ⑤ 恢复 AllFonts：全量回来，比例族重新可选（等宽族也在）。 */
    XFontComboBox_setFontFilters(fc, (int)XFontComboBoxFilter_AllFonts);
    XQ_EQ_I64(XComboBox_count((XComboBox*)fc), allCount);
    XQ_CHECK(XComboBox_findText_2((XComboBox*)fc, propFamily) >= 0);
    XQ_CHECK(XComboBox_findText_2((XComboBox*)fc, monoFamily) >= 0);

    XClassDelete((XClass*)fc);
}

/* ==================== ⑤ 弹层逐族显示字体（P3-62） ================== */
/* Qt 6.8 依据：弹层条目按登记字体渲染（QFontComboBox 的家族委托口径）；
 * 本库以弹层视图 FontRole 承载（XAbstractItemView_setItemFont，借用
 * const XFont*），绘制消费在 XListView.c:434（xlv_drawRowText 的
 * XPainter_setFont）。触发点＝条目重建、登记表变更、弹层显示。
 * 本用例覆盖前两个确定路径（弹层显示路径经 popupShown 自连，需真弹窗，
 * 不在离屏断言内）。 */
XQ_TEST(XFontComboBox, displayFontAppliedToPopupRows)
{
    XFontComboBox* fc = XFontComboBox_create(NULL, 0);
    XFont df;
    XListView* view;
    /* 族名**快照**：setFontFilters 重建走 XComboBox_clear（释放条目 XString）
     * ⇒ 借用指针会悬垂，必须拷成自有缓冲后再跨重建使用。 */
    char family0[256];
    char family1[256];
    int idx0;
    int idx1;

    XQ_REQUIRE(fc != NULL);
    /* 至少两个族可用（字体库只报一个族时补合成族，保证用例确定）。 */
    if (XComboBox_count((XComboBox*)fc) < 2)
        XComboBox_addItem_2((XComboBox*)fc, "XAlignDisplayPopFamily");
    XQ_CHECK(XComboBox_count((XComboBox*)fc) >= 2);
    family0[0] = '\0';
    family1[0] = '\0';
    XStrncpy(family0, XComboBox_itemText_2((XComboBox*)fc, 0),
             sizeof(family0) - 1);
    XStrncpy(family1, XComboBox_itemText_2((XComboBox*)fc, 1),
             sizeof(family1) - 1);
    XQ_REQUIRE(family0[0] != '\0');
    XQ_REQUIRE(family1[0] != '\0');

    view = XComboBox_view((XComboBox*)fc);
    XQ_CHECK_PTR(view);
    /* 未登记：FontRole 为空（回落控件字体）。 */
    XQ_CHECK(XAbstractItemView_itemFont((XAbstractItemView*)view, 0, 0)
             == NULL);

    /* 登记族 0 的显示字体 ⇒ 该行 FontRole 指向登记字体（接口返回借用）。 */
    XFont_init(&df);
    XFont_setFamily(&df, family0);
    XFont_setPointSize(&df, 27);
    XFontComboBox_setDisplayFont(fc, family0, &df);
    {
        const XFont* role =
            XAbstractItemView_itemFont((XAbstractItemView*)view, 0, 0);
        XQ_CHECK_PTR(role);
        if (role) XQ_EQ_I64(XFont_pointSize(role), 27);
    }
    /* 未登记族 1 仍空。 */
    XQ_CHECK(XAbstractItemView_itemFont((XAbstractItemView*)view, 1, 0)
             == NULL);

    /* 列表重建（setFontFilters 走 xfcb_rebuild）后整体重放：族 0 的
     * 新行号仍需带登记字体，未登记族仍空（借用指针不得悬垂）。
     * 先切到 Monospaced 再切回全量——真触发两次重建（同值会早退）。 */
    XFontComboBox_setFontFilters(fc,
                                 (int)XFontComboBoxFilter_MonospacedFonts);
    XFontComboBox_setFontFilters(fc,
                                 (int)XFontComboBoxFilter_AllFonts);
    idx0 = XComboBox_findText_2((XComboBox*)fc, family0);
    idx1 = XComboBox_findText_2((XComboBox*)fc, family1);
    if (idx0 >= 0) {
        const XFont* role =
            XAbstractItemView_itemFont((XAbstractItemView*)view, idx0, 0);
        XQ_CHECK_PTR(role);
        if (role) XQ_EQ_I64(XFont_pointSize(role), 27);
    }
    if (idx1 >= 0)
        XQ_CHECK(XAbstractItemView_itemFont((XAbstractItemView*)view, idx1, 0)
                 == NULL);

    /* 清除登记（font=NULL）⇒ 该行回落空 FontRole。 */
    XFontComboBox_setDisplayFont(fc, family0, NULL);
    if (idx0 >= 0)
        XQ_CHECK(XAbstractItemView_itemFont((XAbstractItemView*)view, idx0, 0)
                 == NULL);
    XClassDeinit((XClass*)&df);

    XClassDelete((XClass*)fc);
}

/* ============ ⑥ 弹层族名后拼样例文本（6672 / qfontcombobox.cpp:256-265） ==== */
/* Qt 的 QFontFamilyDelegate::paint 在族名后拼 sample：族级样例优先
 * （:256 `sampleTextForFontFamily.value(text, system级)`）→ 系统级
 * `sampleTextForWritingSystem.value(system)` → 两级自定义为空（isEmpty）
 * 时回退内建逐系统样例 `QFontDatabase::writingSystemSample(system)`
 * （:260 + qfontdatabase.cpp:2068-2143；系统为 Any 时取 Any 的样例
 * AaBbzZ）；族名与样例之间推进 `text + "  "`（**两个空格**，:258）。
 * 本库弹层是 XListView 单文本行，以 DisplayRole 模型文本承载
 * `"族名  sample"`；闭态 currentFamily/currentText 取组合框 m_items，
 * 保持纯族名。 */

/* Qt writingSystemSample 逐系统样例的 UTF-8 期望（qfontdatabase.cpp
 * :2068-2143 的 u"..." 字面量逐字节照抄，与实现内建表同源）。 */
static const char fc_teluguSample[] =
    "\xe0\xb0\x85" "\xe0\xb0\x95" "\xe0\xb0\xa5" "\xe0\xb0\xb5";
static const char fc_latinSample[] = "Aa" "\xc3\x83" "\xc3\xa1" "Zz";
static const char fc_greekSample[] =
    "\xce\x93" "\xce\xb1" "\xce\xa9" "\xcf\x89";
static const char fc_cyrillicSample[] =
    "\xd0\x94" "\xd0\xb4" "\xd0\xb6" "\xd1\x8f";
static const char fc_scSample[] =
    "\xe4\xb8\xad" "\xe6\x96\x87" "\xe8\x8c\x83" "\xe4\xbe\x8b";
static const char fc_jpSample[] = "\xe3\x82\xb5" "\xe3\x83\xb3"
    "\xe3\x83\x97" "\xe3\x83\xab" "\xe3\x81\xa7" "\xe3\x81\x99";
static const char fc_arSample[] = "\xd8\xa3" "\xd8\xa8" "\xd8\xac"
    "\xd8\xaf" "\xd9\x8a" "\xd8\xa9" " " "\xd8\xb9" "\xd8\xb1" "\xd8\xa8"
    "\xd9\x8a" "\xd8\xa9";
static const char fc_nkoSample[] =
    "\xdf\x8a" "\xdf\x8b" "\xdf\x8c" "\xdf\x8d";

XQ_TEST(XFontComboBox, sampleTextAppendedToPopupRows)
{
    XFontComboBox* fc = XFontComboBox_create(NULL, 0);
    XListView* view;
    const char* rowText;
    int idxA;
    int idxB;
    int system = (int)XFontComboBoxWritingSystem_Telugu;

    XQ_REQUIRE(fc != NULL);
    /* 固定书写系统维度（弹层系统级样例按控件 m_writingSystem 查表，
     * Qt delegate 的 writingSystem 非 Any 时覆盖逐族检测值，:253-254）。
     * 过滤后的原列表可能为空；随后补两条合成族，用例不依赖系统装
     * 特定字体。 */
    XFontComboBox_setWritingSystem(fc, system);
    XQ_EQ_I64(XFontComboBox_writingSystem(fc), system);
    XComboBox_addItem_2((XComboBox*)fc, "XAlignSampleFamA");
    XComboBox_addItem_2((XComboBox*)fc, "XAlignSampleFamB");
    idxA = XComboBox_findText_2((XComboBox*)fc, "XAlignSampleFamA");
    idxB = XComboBox_findText_2((XComboBox*)fc, "XAlignSampleFamB");
    XQ_CHECK(idxA >= 0);
    XQ_CHECK(idxB >= 0);
    if (idxA < 0 || idxB < 0) {
        XClassDelete((XClass*)fc);
        return;
    }

    /* 先建弹层视图（含内部模型），再登记样例：setSampleTextForSystem 的
     * 重放把行文本写成 `"族名  sample"`（无样例时保持纯族名）。 */
    view = XComboBox_view((XComboBox*)fc);
    XQ_CHECK_PTR(view);
    if (!view) {
        XClassDelete((XClass*)fc);
        return;
    }
    XFontComboBox_setSampleTextForSystem(fc, system, "Abc");
    rowText = XAbstractItemView_itemText((XAbstractItemView*)view, idxA, 0,
                                         (int)XItemDataRole_DisplayRole);
    XQ_EQ_STR(rowText, "XAlignSampleFamA  Abc");
    rowText = XAbstractItemView_itemText((XAbstractItemView*)view, idxB, 0,
                                         (int)XItemDataRole_DisplayRole);
    XQ_EQ_STR(rowText, "XAlignSampleFamB  Abc");
    /* 闭态当前族名仍是纯族名（样例只出现在弹层模型文本里）。 */
    XQ_EQ_STR(XFontComboBox_currentFamily(fc),
              XComboBox_itemText_2((XComboBox*)fc,
                                   XComboBox_currentIndex((XComboBox*)fc)));

    /* 族级样例优先于系统级（Qt :256 的 value 覆写语义）。 */
    XFontComboBox_setSampleTextForFont(fc, "XAlignSampleFamA", "Fam");
    rowText = XAbstractItemView_itemText((XAbstractItemView*)view, idxA, 0,
                                         (int)XItemDataRole_DisplayRole);
    XQ_EQ_STR(rowText, "XAlignSampleFamA  Fam");
    rowText = XAbstractItemView_itemText((XAbstractItemView*)view, idxB, 0,
                                         (int)XItemDataRole_DisplayRole);
    XQ_EQ_STR(rowText, "XAlignSampleFamB  Abc");

    /* 移除系统样例 ⇒ B 行回退内建 Telugu 样例（Qt :260 的
     * writingSystemSample 回退，qfontdatabase.cpp:2124；旧行为「回纯族名」
     * 是无内建表时的缺口，2026-12-10 内建表落地后订正）；A 行仍走族级
     * 样例（优先级保持）。 */
    XFontComboBox_setSampleTextForSystem(fc, system, NULL);
    rowText = XAbstractItemView_itemText((XAbstractItemView*)view, idxB, 0,
                                         (int)XItemDataRole_DisplayRole);
    XQ_CHECK(rowText && XStrncmp(rowText, "XAlignSampleFamB  ", 18) == 0);
    XQ_EQ_STR(rowText ? rowText + 18 : NULL, fc_teluguSample);
    rowText = XAbstractItemView_itemText((XAbstractItemView*)view, idxA, 0,
                                         (int)XItemDataRole_DisplayRole);
    XQ_EQ_STR(rowText, "XAlignSampleFamA  Fam");

    /* 移除族级样例 ⇒ A 行同样回退内建 Telugu 样例（无样例残留）。 */
    XFontComboBox_setSampleTextForFont(fc, "XAlignSampleFamA", NULL);
    rowText = XAbstractItemView_itemText((XAbstractItemView*)view, idxA, 0,
                                         (int)XItemDataRole_DisplayRole);
    XQ_CHECK(rowText && XStrncmp(rowText, "XAlignSampleFamA  ", 18) == 0);
    XQ_EQ_STR(rowText ? rowText + 18 : NULL, fc_teluguSample);

    XClassDelete((XClass*)fc);
}

/* ====== ⑥-2 内建逐系统样例回退（qfontcombobox.cpp:260 +
 *        qfontdatabase.cpp:2068-2143）====== */
/* Qt 弹层在两级自定义样例为空（isEmpty）时回退内建逐系统样例
 * writingSystemSample(system)；系统为 Any 时取 Any 的样例（AaBbzZ——
 * Qt 本尊 Any+无自定义时不画样例 :257 外层闸，但 Any 时逐族检测
 * writingSystemForFont :206/:253-254 后多数行取具体系统样例，缺省弹层
 * 每行「族名␣␣样例」；本库无逐族检测，以 Any 的内建样例承载同一弹层
 * 形态，登记有界差异见实现文件尾注 ③）。旧行为：无内建表 ⇒ 缺省弹层
 * 每行纯族名、族级空串让整行无样例——以下断言逐条杀死旧行为。 */
XQ_TEST(XFontComboBox, builtinSampleFallbackRows)
{
    static const struct
    {
        int m_system;        /**< 书写系统维度。 */
        const char* m_expect;/**< 内建样例期望（UTF-8，Qt 原文逐字节）。 */
    } fc_spots[] = {
        { (int)XFontComboBoxWritingSystem_Any, "AaBbzZ" },
        { (int)XFontComboBoxWritingSystem_Latin, fc_latinSample },
        { (int)XFontComboBoxWritingSystem_Symbol, "AaBbzZ" },
        { (int)XFontComboBoxWritingSystem_Greek, fc_greekSample },
        { (int)XFontComboBoxWritingSystem_Cyrillic, fc_cyrillicSample },
        { (int)XFontComboBoxWritingSystem_SimplifiedChinese, fc_scSample },
        { (int)XFontComboBoxWritingSystem_Japanese, fc_jpSample },
        { (int)XFontComboBoxWritingSystem_Arabic, fc_arSample },
        { (int)XFontComboBoxWritingSystem_Nko, fc_nkoSample },
        { (int)XFontComboBoxWritingSystem_Telugu, fc_teluguSample }
    };
    XFontComboBox* fc = XFontComboBox_create(NULL, 0);
    XListView* view;
    const char* rowText;
    int idx;
    int k;

    XQ_REQUIRE(fc != NULL);
    view = XComboBox_view((XComboBox*)fc);
    XQ_CHECK_PTR(view);
    if (!view) {
        XClassDelete((XClass*)fc);
        return;
    }

    /* 逐维度 Spot check：行文本 = 「族名  内建样例」（逐字节等于 Qt 原文；
     * 切系统经 rebuild 重填，合成族逐轮补回，重放拍由
     * setSampleTextForSystem(…, NULL) 的无变更重放承担）。 */
    for (k = 0; k < (int)(sizeof(fc_spots) / sizeof(fc_spots[0])); ++k) {
        XFontComboBox_setWritingSystem(fc, fc_spots[k].m_system);
        XComboBox_addItem_2((XComboBox*)fc, "XAlignBuiltinFam");
        idx = XComboBox_findText_2((XComboBox*)fc, "XAlignBuiltinFam");
        XQ_CHECK(idx >= 0);
        if (idx < 0) continue;
        XFontComboBox_setSampleTextForSystem(fc, fc_spots[k].m_system, NULL);
        rowText = XAbstractItemView_itemText(
            (XAbstractItemView*)view, idx, 0,
            (int)XItemDataRole_DisplayRole);
        XQ_CHECK(rowText &&
                 XStrncmp(rowText, "XAlignBuiltinFam  ", 18) == 0);
        XQ_EQ_STR(rowText ? rowText + 18 : NULL, fc_spots[k].m_expect);
    }

    /* 回 Any 维度验优先级/空串语义（Qt :255-260 同形）。 */
    XFontComboBox_setWritingSystem(
        fc, (int)XFontComboBoxWritingSystem_Any);
    XComboBox_addItem_2((XComboBox*)fc, "XAlignPrioFam");
    idx = XComboBox_findText_2((XComboBox*)fc, "XAlignPrioFam");
    XQ_CHECK(idx >= 0);
    if (idx < 0) {
        XClassDelete((XClass*)fc);
        return;
    }
    XFontComboBox_setSampleTextForSystem(
        fc, (int)XFontComboBoxWritingSystem_Any, NULL); /* 重放拍。 */
    rowText = XAbstractItemView_itemText(
        (XAbstractItemView*)view, idx, 0, (int)XItemDataRole_DisplayRole);
    XQ_EQ_STR(rowText, "XAlignPrioFam  AaBbzZ");
    /* 系统级自定义胜过内建（Qt :256 的系统级在 value 缺省位生效）。 */
    XFontComboBox_setSampleTextForSystem(
        fc, (int)XFontComboBoxWritingSystem_Any, "Sys");
    rowText = XAbstractItemView_itemText(
        (XAbstractItemView*)view, idx, 0, (int)XItemDataRole_DisplayRole);
    XQ_EQ_STR(rowText, "XAlignPrioFam  Sys");
    /* 系统级空串按 isEmpty 跳过 ⇒ 回内建 Any 样例（旧行为「登记空串
     * 胜出 ⇒ 整行无样例」→ 杀）。 */
    XFontComboBox_setSampleTextForSystem(
        fc, (int)XFontComboBoxWritingSystem_Any, "");
    rowText = XAbstractItemView_itemText(
        (XAbstractItemView*)view, idx, 0, (int)XItemDataRole_DisplayRole);
    XQ_EQ_STR(rowText, "XAlignPrioFam  AaBbzZ");
    /* 恢复非空系统级，再验「族级空串遮蔽系统级直达内建回退」——Qt
     * :256 的 QHash::value 语义：族级键存在（哪怕空串）即不吃系统级
     * 缺省参数；:260 的 isEmpty 分支落内建样例。 */
    XFontComboBox_setSampleTextForSystem(
        fc, (int)XFontComboBoxWritingSystem_Any, "Sys");
    XFontComboBox_setSampleTextForFont(fc, "XAlignPrioFam", "");
    rowText = XAbstractItemView_itemText(
        (XAbstractItemView*)view, idx, 0, (int)XItemDataRole_DisplayRole);
    XQ_EQ_STR(rowText, "XAlignPrioFam  AaBbzZ");
    /* 移除族级空串 ⇒ 落回系统级自定义 "Sys"（优先级链回归）。 */
    XFontComboBox_setSampleTextForFont(fc, "XAlignPrioFam", NULL);
    rowText = XAbstractItemView_itemText(
        (XAbstractItemView*)view, idx, 0, (int)XItemDataRole_DisplayRole);
    XQ_EQ_STR(rowText, "XAlignPrioFam  Sys");
    /* 移除系统级 ⇒ 落回内建 Any 样例。 */
    XFontComboBox_setSampleTextForSystem(
        fc, (int)XFontComboBoxWritingSystem_Any, NULL);
    rowText = XAbstractItemView_itemText(
        (XAbstractItemView*)view, idx, 0, (int)XItemDataRole_DisplayRole);
    XQ_EQ_STR(rowText, "XAlignPrioFam  AaBbzZ");
    /* 族级非空仍旧最高优先（压过内建）。 */
    XFontComboBox_setSampleTextForFont(fc, "XAlignPrioFam", "Fam");
    rowText = XAbstractItemView_itemText(
        (XAbstractItemView*)view, idx, 0, (int)XItemDataRole_DisplayRole);
    XQ_EQ_STR(rowText, "XAlignPrioFam  Fam");

    XClassDelete((XClass*)fc);
}

/* ====== ⑥-3 内建样例表覆盖全部合法书写系统（表空洞锁）====== */
/* 逐系统（0..33）切维度后行文本必须带非空内建样例：内建表缺项会让该
 * 系统回「纯族名」（旧行为形态）⇒ 前缀/长度断言变红。 */
XQ_TEST(XFontComboBox, builtinSampleCoversAllSystems)
{
    XFontComboBox* fc = XFontComboBox_create(NULL, 0);
    XListView* view;
    int sys;

    XQ_REQUIRE(fc != NULL);
    view = XComboBox_view((XComboBox*)fc);
    XQ_CHECK_PTR(view);
    if (!view) {
        XClassDelete((XClass*)fc);
        return;
    }
    for (sys = 0; sys < (int)XFontComboBoxWritingSystem_WritingSystemsCount;
         ++sys) {
        const char* rowText;
        int idx;
        XFontComboBox_setWritingSystem(fc, sys);
        XQ_EQ_I64(XFontComboBox_writingSystem(fc), sys);
        XComboBox_addItem_2((XComboBox*)fc, "XAlignSweepFam");
        idx = XComboBox_findText_2((XComboBox*)fc, "XAlignSweepFam");
        XQ_CHECK(idx >= 0);
        if (idx < 0) continue;
        /* 无登记变更的重放拍：让新行按当前系统维度组装内建样例。 */
        XFontComboBox_setSampleTextForSystem(fc, sys, NULL);
        rowText = XAbstractItemView_itemText(
            (XAbstractItemView*)view, idx, 0,
            (int)XItemDataRole_DisplayRole);
        XQ_CHECK(rowText &&
                 XStrncmp(rowText, "XAlignSweepFam  ", 16) == 0);
        XQ_CHECK(rowText && XStrlen(rowText) > 16);
    }
    XClassDelete((XClass*)fc);
}


#if defined(_WIN32)
/* ====== ④c Windows GDI 等宽位（SP-12 真机验收用） ======
 * 对齐依据：QFontDatabase::isFixedPitch 的 Windows 后端把
 * `!(tmPitchAndFamily & TMPF_FIXED_PITCH)` 写入 QtFontFamily::fixedPitch
 * （qwindowsfontdatabase.cpp:466；FT 变体 qwindowsfontdatabase_ft.cpp:152；
 * 运行时字体引擎 qwindowsfontengine.cpp:212）。该位**反语义**：置位=非
 * 等宽。本用例只做**元数据口径**的已知族对拍：GDI 的 TMPF_FIXED_PITCH
 * 不看 'i'/'W' 推进宽，所以 Consolas/Courier New 必须 true、Arial/Segoe UI
 * 必须 false（本机 Windows 字体缺失时按候选表换，一个都找不到才跳过）。
 * 通过后 L7316 的 Windows 分支才可从「未验证」升级为「已验证」；
 * 本文件在 Linux 编译时该块整体裁剪，不影响 Linux 门禁。 */
XQ_TEST(XFontComboBox, windowsGdiFixedPitchMetadata)
{
    static const char* const kMonoCandidates[] = {
        "Consolas", "Courier New", "Lucida Console", "MS Gothic"
    };
    static const char* const kPropCandidates[] = {
        "Arial", "Times New Roman", "Segoe UI", "Microsoft YaHei"
    };
    XFontComboBox* fc = XFontComboBox_create(NULL, 0);
    const char* monoFamily;
    const char* propFamily;
    int allCount;
    int filteredCount;
    int i;

    XQ_REQUIRE(fc != NULL);
    allCount = XComboBox_count((XComboBox*)fc);
    monoFamily = fc_firstPresentFamily(
        fc, kMonoCandidates,
        (int)(sizeof(kMonoCandidates) / sizeof(kMonoCandidates[0])));
    propFamily = fc_firstPresentFamily(
        fc, kPropCandidates,
        (int)(sizeof(kPropCandidates) / sizeof(kPropCandidates[0])));
    if (!monoFamily || !propFamily) {
        XQ_CHECK_MSG(true, "[skip] Windows GDI fixed-pitch: no candidate "
                           "family installed");
        XClassDelete((XClass*)fc);
        return;
    }

    /* ① 已知等宽族 true（TMPF_FIXED_PITCH 清零）。 */
    XQ_CHECK_MSG(XPlatformFontDatabase_isFixedPitch(monoFamily),
                 "Windows GDI: %s must be fixed pitch", monoFamily);
    /* ② 已知比例族 false（TMPF_FIXED_PITCH 置位）。 */
    XQ_CHECK_MSG(!XPlatformFontDatabase_isFixedPitch(propFamily),
                 "Windows GDI: %s must be proportional", propFamily);
    /* ③ 不存在的族：GDI 会替换成缺省 face，但替换族元数据不得采信。 */
    XQ_CHECK(!XPlatformFontDatabase_isFixedPitch("XAlignNoSuchFamily#GDI"));
    XQ_CHECK(!XPlatformFontDatabase_isFixedPitch(NULL));
    XQ_CHECK(!XPlatformFontDatabase_isFixedPitch(""));

    /* ④ 消费者（XFontComboBox::setFontFilters）真的按平台谓词筛。 */
    XFontComboBox_setFontFilters(fc,
                                 (int)XFontComboBoxFilter_MonospacedFonts);
    filteredCount = XComboBox_count((XComboBox*)fc);
    XQ_CHECK(filteredCount > 0);
    XQ_CHECK(XComboBox_findText_2((XComboBox*)fc, monoFamily) >= 0);
    XQ_CHECK(XComboBox_findText_2((XComboBox*)fc, propFamily) < 0);
    for (i = 0; i < filteredCount; ++i) {
        const char* family = XComboBox_itemText_2((XComboBox*)fc, i);
        if (family && family[0])
            XQ_CHECK(XPlatformFontDatabase_isFixedPitch(family));
    }
    XFontComboBox_setFontFilters(fc, (int)XFontComboBoxFilter_AllFonts);
    XQ_EQ_I64(XComboBox_count((XComboBox*)fc), allCount);

    XClassDelete((XClass*)fc);
}
#endif /* _WIN32（Windows GDI 元数据验收） */

#endif /* XGUI_ON && XWIDGET_ON && XCOMBOBOX_ON && XFONTCOMBOBOX_ON */
