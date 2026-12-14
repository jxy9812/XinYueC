/**
 * @file       XPlainTextEditAlignTest.c
 * @brief      XPlainTextEdit 与 Qt 6.8 QPlainTextEdit 的对齐契约测试。
 * @details    覆盖：
 *             - 构造默认值（QPlainTextEdit 文档口径：lineWrapMode
 *               WidgetWidth、wordWrapMode WordWrap、tabStopDistance 80（qreal，
 *               Qt 6.8 探针 80.0）、cursorWidth 1、只读 false、overwriteMode
 *               false、backgroundVisible true、centerOnScroll false、
 *               tabChangesFocus false、maximumBlockCount 0）；
 *             - **centerCursor 的动作语义**（P0-29：Qt 的 `void centerCursor()`
 *               把光标行竖向居中，不是布尔属性）与两参
 *               `inputMethodQuery(query, argument)` 重载（P3-06）；
 *             - setDocument 不接管外部文档（P0-28 壳侧契约：换挂不释放、
 *               NULL 回退内部文档、外部文档归调用方）；
 *             - setPlainText/appendPlainText/insertPlainText/clear 与
 *               blockCount/lineCount 的联动；
 *             - maximumBlockCount 超限丢弃最旧块（Qt
 *               QTextDocumentPrivate::ensureMaximumBlockCount 同口径）；
 *             - undo/redo 与 isUndoRedoEnabled；
 *             - **插入点取光标位置**（Qt 6.8.0 实测：setPlainText 后光标在
 *               文首 position 0，insertPlainText 从文首插入；undo 后回 0、
 *               redo 后回到重做串尾）；
 *             - 只读只拦键盘交互、不拦程序化插入（qplaintextedit.cpp:2690
 *               直通控制器的 insertPlainText，无 readOnly 守卫）；
 *             - find 命中/未命中；
 *             - **print 空承载**（本轮补齐的 API，qplaintextedit.h:148；
 *               无 QPagedPaintDevice 基础设施，调用不产生副作用）；
 *             - 光标行列往返与 cursorRect/cursorForPosition 一致性；
 *             - **appendHtml 的文档层字符格式保留**（对标 Qt
 *               QPlainTextEdit::appendHtml 的 insertHtml 语义；矩阵偏差项，
 *               2026-11-22：多次追加格式不丢、maximumBlockCount 裁剪后
 *               存活块保格式、显示仍纯文本）；
 *             - **文档标题的真源＝文档元信息**（setDocumentTitle 写
 *               document()->setMetaInformation、documentTitle 读
 *               document()->metaInformation，qplaintextedit.h:83-86；
 *               2026-11-22：setHtml 的 `<title>` 直接经 getter 可见，
 *               壳字段 m_documentTitle 仅作无文档裁剪档的回落镜像）；
 *             - 父子析构。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XPlainTextEdit.h"
#include "XTextControl.h"
#include "XWidget.h"
#include "XClass.h"
#include "XMemory.h"
#include "XAbstractScrollArea.h"
#include "XScrollBar.h"
#include "XString.h"
#include "XMenu.h"    /* createStandardContextMenu(_2) 的动作灰化断言。 */
#include "XAction.h"  /* 按文案定位菜单项读启用态。 */
#include "XVector.h"
#include "XVariant.h" /* loadResource 虚槽回归：资源变体载体。 */
#include "XImage.h"   /* backgroundVisible 绘制口径的离屏取像（XWidget_grab）。 */
#include "XPalette.h" /* 绘制判据用自定义 Base/Window 色。 */
#if XTEXTDOCUMENT_ON
#include "XTextDocument.h"
#include "XTextDocumentLayout.h" /* tabStopDistance 落文档选项的转推锁。 */
#include "XTextFormat.h" /* mergeCurrentCharFormat 的 XTextCharFormat 载体。 */
#endif
#if XINPUTMETHOD_ON
#include "XInputMethod.h"
#include "XVariant.h"
#endif

#include <stdio.h>
#include <string.h>
#include <stdint.h>

#if XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON

XQ_TEST(XPlainTextEdit, defaultsAndText)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    char* text;
    XQ_REQUIRE(pte != NULL);

    XQ_CHECK(!XPlainTextEdit_isReadOnly(pte));
    XQ_EQ_I64(XPlainTextEdit_lineWrapMode(pte),
              XPlainTextEditMode_WidgetWidth);
    XQ_EQ_I64(XPlainTextEdit_wordWrapMode(pte), XTextControlWrap_WordWrap);
    XQ_EQ_I64(XPlainTextEdit_maximumBlockCount(pte), 0);
    XQ_EQ_I64(XPlainTextEdit_blockCount(pte), 1);
    XQ_EQ_I64(XPlainTextEdit_lineCount(pte), 1);
    XQ_CHECK(XPlainTextEdit_isUndoRedoEnabled(pte));
    XQ_EQ_I64(XPlainTextEdit_cursorWidth(pte), 1);
    XQ_CHECK(XPlainTextEdit_tabStopDistance(pte) == 80.0); /* Qt 探针 80.0。 */
    XQ_CHECK(!XPlainTextEdit_centerOnScroll(pte));
    /* centerCursor 是**动作**不是属性（Qt 的 void centerCursor()）⇒ 无
       「默认值」可断言；行为断言见 centerCursorAndInputMethodQuery。 */
    XQ_CHECK(XPlainTextEdit_backgroundVisible(pte));
    XQ_CHECK(!XPlainTextEdit_tabChangesFocus(pte));
    XQ_CHECK(!XPlainTextEdit_overwriteMode(pte));

    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "");
    XFree_System(text);

    /* 多块往返：块数/行数/纯文本三者同源。 */
    XPlainTextEdit_setPlainText(pte, "a\nb\nc");
    XQ_EQ_I64(XPlainTextEdit_blockCount(pte), 3);
    XQ_EQ_I64(XPlainTextEdit_lineCount(pte), 3);
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "a\nb\nc");
    XFree_System(text);

    /* appendPlainText：文末新起一段。 */
    XPlainTextEdit_appendPlainText(pte, "d");
    XQ_EQ_I64(XPlainTextEdit_blockCount(pte), 4);
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "a\nb\nc\nd");
    XFree_System(text);

    /* clear：回到单空块。 */
    XPlainTextEdit_clear(pte);
    XQ_EQ_I64(XPlainTextEdit_blockCount(pte), 1);
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "");
    XFree_System(text);

    XClassDelete((XClass*)pte);
}

/**
 * @brief 抓图取逻辑坐标 (x,y) 处像素（按 dpr 折算物理坐标）。
 * @return 成功（抓图非空）返回 true 并写 *out；否则 false。
 */
static bool xpe_grabPixel(XPlainTextEdit* pte, int x, int y, uint32_t* out)
{
    XImage* img;
    int w;
    int iw;
    int dpr;
    if (!pte || !out) return false;
    img = XWidget_grab((XWidget*)pte);
    if (!img) return false;
    w = XWidget_width((XWidget*)pte);
    iw = XImage_width(img);
    dpr = (w > 0 && iw >= w) ? (iw + w - 1) / w : 1;
    *out = XImage_pixel(img, x * dpr, y * dpr);
    XClassDelete((XClass*)img);
    return true;
}

/**
 * @brief backgroundVisible 的两态绘制语义（对标 Qt 6.8 paintEvent）。
 * @details Qt 口径（qplaintextedit.cpp:2014-2016 + :2838-2843）：
 *          - 视口**恒**为调色板 Base（QAbstractScrollAreaPrivate::init 的
 *            viewport->setBackgroundRole(Base) + autoFillBackground(true)，
 *            qabstractscrollarea.cpp:252-253）⇒ `false` 是正常不透明纸面；
 *          - `true` **只**补「文档末行以下、内容未盖满」区域为 palette
 *            Window（`if (backgroundVisible() && !block.isValid() &&
 *            offset.y() <= er.bottom() …) fillRect(…, palette().window())`）；
 *            **不是**整视口刷白。
 *          旧实现：true ⇒ 整视口 0xFFFFFFFF，false ⇒ 什么都不画（父层/
 *          grab 底色透出）⇒ 两态语义都与 Qt 不符。本用例用自定义
 *          Base/Window 两色（刻意避开白与 grab 缺省回填值）作判据：
 *          旧实现在 false（下方 = Window 回填）与 true（下方 = 纯白、
 *          文档区 ≠ 自定义 Base）下均直接红。
 * @note   文档末行高度取 `XTextControl_blockBoundingRect`（Qt 的
 *         offset.y() 累计口径），空文档也有一个空块 ⇒ 下方区域可测。
 */
XQ_TEST(XPlainTextEdit, backgroundVisiblePaintSemantics)
{
    const uint32_t kBase = 0xFF112233u;   /* Base 判据色（非白）。 */
    const uint32_t kWindow = 0xFF445566u; /* Window 判据色（非白/非零）。 */
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XPalette palette;
    uint32_t pxDoc = 0;
    uint32_t pxBelow = 0;
    XQ_REQUIRE(pte != NULL);

    XWidget_resize((XWidget*)pte, 200, 120);
    XPlainTextEdit_setPlainText(pte, "abc");
    /* 自定义调色板：绘制读控件调色板（xpe_color → XWidget_palette）。 */
    palette = XWidget_palette((XWidget*)pte);
    XPalette_setColor(&palette, XPaletteColorGroup_Active,
                      XPaletteColorRole_Base,
                      XColor_create_rgb(0x11, 0x22, 0x33, 0xFF));
    XPalette_setColor(&palette, XPaletteColorGroup_Active,
                      XPaletteColorRole_Window,
                      XColor_create_rgb(0x44, 0x55, 0x66, 0xFF));
    XWidget_setPalette((XWidget*)pte, &palette);

    /* false：整幅视口（含文档末行以下）都是 Base —— 正常不透明纸面。 */
    XPlainTextEdit_setBackgroundVisible(pte, false);
    XQ_CHECK_MSG(xpe_grabPixel(pte, 150, 4, &pxDoc),
                 "grab 失败（文档区）");
    XQ_EQ_I64(pxDoc, kBase);
    XQ_CHECK_MSG(xpe_grabPixel(pte, 150, 100, &pxBelow),
                 "grab 失败（末行以下）");
    XQ_EQ_I64(pxBelow, kBase);

    /* true：文档区仍是 Base；末行以下补 Window（两区可辨）。 */
    XPlainTextEdit_setBackgroundVisible(pte, true);
    XQ_CHECK_MSG(xpe_grabPixel(pte, 150, 4, &pxDoc),
                 "grab 失败（文档区）");
    XQ_EQ_I64(pxDoc, kBase);
    XQ_CHECK_MSG(xpe_grabPixel(pte, 150, 100, &pxBelow),
                 "grab 失败（末行以下）");
    XQ_EQ_I64(pxBelow, kWindow);

    XClassDelete((XClass*)pte);
}

XQ_TEST(XPlainTextEdit, maxBlockCountTrimsOldest)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    char* text;
    XQ_REQUIRE(pte != NULL);

    XPlainTextEdit_setPlainText(pte, "1\n2\n3\n4");
    XQ_EQ_I64(XPlainTextEdit_blockCount(pte), 4);
    XPlainTextEdit_setMaximumBlockCount(pte, 2);
    XQ_EQ_I64(XPlainTextEdit_maximumBlockCount(pte), 2);
    XQ_EQ_I64(XPlainTextEdit_blockCount(pte), 2);
    /* Qt 探针：setMaximumBlockCount(任意值) 后 document()->isUndoRedoEnabled()
       == 0（qtextdocument.cpp:518-524，无条件关闭）。 */
    XQ_CHECK(!XPlainTextEdit_isUndoRedoEnabled(pte));
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "3\n4");
    XFree_System(text);

    /* 装载路径同样裁剪（setPlainText 走 xpe_tailStart 预处理）。 */
    XPlainTextEdit_setPlainText(pte, "a\nb\nc");
    XQ_EQ_I64(XPlainTextEdit_blockCount(pte), 2);
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "b\nc");
    XFree_System(text);

    /* 负值原样保存（Qt 探针 setMaximumBlockCount(-4) 后返回 -4），
       且负值同样关闭撤销/重做（探针 undoRedo=0）。 */
    XPlainTextEdit_setUndoRedoEnabled(pte, true);
    XPlainTextEdit_setMaximumBlockCount(pte, -1);
    XQ_EQ_I64(XPlainTextEdit_maximumBlockCount(pte), -1);
    XQ_CHECK(!XPlainTextEdit_isUndoRedoEnabled(pte));

    /* 0 也关闭撤销/重做（探针 max=0 后 undoRedo=0），但不再裁剪。 */
    XPlainTextEdit_setPlainText(pte, "x\ny\nz");
    XPlainTextEdit_setUndoRedoEnabled(pte, true);
    XPlainTextEdit_setMaximumBlockCount(pte, 0);
    XQ_EQ_I64(XPlainTextEdit_maximumBlockCount(pte), 0);
    XQ_EQ_I64(XPlainTextEdit_blockCount(pte), 3);
    XQ_CHECK(!XPlainTextEdit_isUndoRedoEnabled(pte));

    XClassDelete((XClass*)pte);
}

XQ_TEST(XPlainTextEdit, tabStopDistanceIsReal)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XQ_REQUIRE(pte != NULL);
    /* Qt 6.8：qreal 参数、浮点原样往返（探针 64.5 往返成立）、
       非正值忽略（探针 -5 保持 64.5）。 */
    XPlainTextEdit_setTabStopDistance(pte, 64.5);
    XQ_CHECK(XPlainTextEdit_tabStopDistance(pte) == 64.5);
    XPlainTextEdit_setTabStopDistance(pte, -5.0);
    XQ_CHECK(XPlainTextEdit_tabStopDistance(pte) == 64.5);
    XClassDelete((XClass*)pte);
}

/* ==================== tabStopDistance → 文档缺省选项落地（2026-11-21） ===== */

#if XTEXTDOCUMENT_ON
/**
 * @brief      setTabStopDistance 必须把值写进控制器文档的 defaultTextOption。
 * @details    Qt QPlainTextEdit::setTabStopDistance（qplaintextedit.cpp:
 *             2494-2501）的真消费端是 document()->setDefaultTextOption，
 *             制表位展开由 QTextLayout 读该选项兑现。旧实现只写壳字段
 *             m_tabStopDistance ⇒ 改了没反应（state-only 死属性）。
 *             回归锁：壳字段往返 + 文档选项跟随 + 布局器选项跟随 +
 *             负值忽略不改文档 + 同值不重排。
 */
XQ_TEST(XPlainTextEdit, tabStopDistanceReachesDocumentOption)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTextDocumentLayout* layout;
    XTextOption option;
    XQ_REQUIRE(pte != NULL);

    doc = XPlainTextEdit_document(pte);
    XQ_REQUIRE(doc != NULL);
    layout = XTextDocument_documentLayout(doc);
    XQ_REQUIRE(layout != NULL);

    /* 初值：文档/布局器 tab=80（qtextdocument_p.cpp:173 缺省）。 */
    option = XTextDocument_defaultTextOption(doc);
    XQ_CHECK(option.m_tabStopDistance == 80.0);

    /* 改壳属性 ⇒ 文档选项 + 布局器选项必须跟随（旧实现这里不动）。 */
    XPlainTextEdit_setTabStopDistance(pte, 48.0);
    XQ_CHECK(XPlainTextEdit_tabStopDistance(pte) == 48.0);
    option = XTextDocument_defaultTextOption(doc);
    XQ_CHECK_MSG(option.m_tabStopDistance == 48.0,
                 "文档缺省选项的 tab 应随壳 setter 更新（实得 %f）",
                 (double)option.m_tabStopDistance);
    XTextDocumentLayout_textOption(layout, &option);
    XQ_CHECK_MSG(option.m_tabStopDistance == 48.0,
                 "布局器选项的 tab 应随文档转推更新（实得 %f）",
                 (double)option.m_tabStopDistance);

    /* 负值忽略：壳字段与文档选项都不变。 */
    XPlainTextEdit_setTabStopDistance(pte, -5.0);
    XQ_CHECK(XPlainTextEdit_tabStopDistance(pte) == 48.0);
    option = XTextDocument_defaultTextOption(doc);
    XQ_CHECK(option.m_tabStopDistance == 48.0);

    XClassDelete((XClass*)pte);
}
#endif /* XTEXTDOCUMENT_ON */

/* ============ 文档标题 = 文档 meta（2026-11-22） ============ */

#if XTEXTDOCUMENT_ON
/**
 * @brief      setDocumentTitle 写文档 meta、documentTitle 读文档 meta。
 * @details    对标 Qt 6.8 QPlainTextEdit 的两处 inline（qplaintextedit.h:
 *             83-86）：
 *             - `setDocumentTitle` ⇒ `document()->setMetaInformation(
 *               DocumentTitle, title)`；
 *             - `documentTitle` ⇒ `document()->metaInformation(DocumentTitle)`。
 *             旧实现只写/只读壳字段 m_documentTitle ⇒ 文档层（setHtml 的
 *             `<title>`、setDocument 换入的外部文档）与控件 getter 两张皮。
 *             回归锁：
 *             ① UTF-8 setter ⇒ 文档 meta 可见且 getter 一致；
 *             ② XString setter 同口径（NULL ⇒ 空串，Qt 传空 QString）；
 *             ③ 文档层 setHtml 的 `<title>` 直接经 getter 可见（真源不是
 *                壳字段被同步）。
 * @note      壳字段保留为镜像：文档缺席/无标题时 getter 回落它
 *            （XTEXTDOCUMENT_ON=0 裁剪档不破）。
 */
XQ_TEST(XPlainTextEdit, documentTitleReadsDocumentMeta)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XString* title;
    XString* arg;
    const char* meta;
    XQ_REQUIRE(pte != NULL);
    doc = XPlainTextEdit_document(pte);
    XQ_REQUIRE(doc != NULL);

    /* ① UTF-8 setter：写进文档 DocumentTitle（Qt inline 口径）。 */
    XPlainTextEdit_setDocumentTitle_2(pte, "Meta标题");
    meta = XTextDocument_metaInformation(
        doc, (int)XTDMetaInformation_DocumentTitle);
    XQ_REQUIRE(meta != NULL);
    XQ_EQ_STR(meta, "Meta标题");
    title = XPlainTextEdit_documentTitle(pte);
    XQ_REQUIRE(title != NULL);
    XQ_EQ_STR(XString_toUtf8(title), "Meta标题");
    XClassDelete((XClass*)title);

    /* ② XString setter 同口径；NULL ⇒ 清空（Qt 传空 QString）。 */
    arg = XString_create();
    XQ_REQUIRE(arg != NULL);
    XString_assign_utf8(arg, "XString标题");
    XPlainTextEdit_setDocumentTitle(pte, arg);
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle),
              "XString标题");
    title = XPlainTextEdit_documentTitle(pte);
    XQ_REQUIRE(title != NULL);
    XQ_EQ_STR(XString_toUtf8(title), "XString标题");
    XClassDelete((XClass*)title);
    XPlainTextEdit_setDocumentTitle(pte, NULL);
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle),
              "");
    title = XPlainTextEdit_documentTitle(pte);
    XQ_REQUIRE(title != NULL);
    /* XString 空串的 XString_toUtf8 返回 NULL ⇒ 用长度断言空。 */
    XQ_EQ_SIZE(XString_toUtf8_length(title), 0);
    XClassDelete((XClass*)title);
    XClassDelete((XClass*)arg);

    /* ③ 文档层 setHtml 的 <title> 直接可见（getter 真源＝文档 meta，
       不依赖壳字段被同步）。 */
    XTextDocument_setHtml(
        doc,
        "<html><head><title>DocT</title></head><body>body</body></html>");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle),
              "DocT");
    title = XPlainTextEdit_documentTitle(pte);
    XQ_REQUIRE(title != NULL);
    XQ_EQ_STR(XString_toUtf8(title), "DocT");
    XClassDelete((XClass*)title);

    /* ④ 有文档 ⇒ 只读文档 meta：setDocumentTitle 之后 setPlainText 清掉
       文档标题（XTextDocument 私有 clear 清 m_title，qtextdocument_p.cpp
       的 init/clear 同口径），getter 必须随之为空——**不得**回看壳字段
       镜像（Qt qplaintextedit.h:85-86 无镜像规则；改前回读旧标题 "T"）。 */
    XPlainTextEdit_setDocumentTitle_2(pte, "T");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle),
              "T");
    XPlainTextEdit_setPlainText(pte, "reset");
    XQ_EQ_STR(XTextDocument_metaInformation(
                  doc, (int)XTDMetaInformation_DocumentTitle),
              "");
    title = XPlainTextEdit_documentTitle(pte);
    XQ_REQUIRE(title != NULL);
    XQ_EQ_SIZE(XString_toUtf8_length(title), 0);
    XClassDelete((XClass*)title);
    XTextDocument_clear(doc); /* clear 同样清标题（公开 clear 口径）。 */
    title = XPlainTextEdit_documentTitle(pte);
    XQ_REQUIRE(title != NULL);
    XQ_EQ_SIZE(XString_toUtf8_length(title), 0);
    XClassDelete((XClass*)title);

    XClassDelete((XClass*)pte);
}
#endif /* XTEXTDOCUMENT_ON */

/* ============ appendHtml 文档层字符格式保留（2026-11-22） ============ */

#if XTEXTDOCUMENT_ON
/**
 * @brief      appendHtml 必须把字符格式解析进**文档**（显示仍纯文本）。
 * @details    矩阵偏差残留：X 原走 XTextControl_appendHtml，只做「剥标签 +
 *             锚点提取」、字符格式全丢；Qt QPlainTextEdit::appendHtml
 *             （qplaintextedit.cpp:3068-3072 → QPlainTextEditPrivate::append
 *             :2985-3045 → QWidgetTextControlPrivate::append :3237-3265）是
 *             `tmp.insertHtml` **保留字符格式**（本机探针 `<b>bold</b>` ⇒
 *             文档 fontWeight=700），显示由 QPlainTextDocumentLayout 按纯
 *             文本画（QPlainTextEdit 的真语义：文档层保格式、显示纯文本）。
 *             回归锁：
 *             ① 单次 appendHtml ⇒ 文档片段 bold 置位、显示剥标签；
 *             ② 多次 appendHtml ⇒ **既有格式不丢**（第二段 italic 不得抹掉
 *                第一段 bold）；
 *             ③ 下划线/删除线/描色同一次解析逐片段落地；
 *             ④ 文档 toPlainText 与控件 toPlainText 同文（投影一致）；
 *             ⑤ 文档 toHtml 能导出格式（切换控件/导出不丢）；
 *             ⑥ 锚点提取保持（既有控制器路径未换）；
 *             ⑦ **已知有界差异**：appendHtml 之后任一明文编辑 ⇒ 控制器
 *                镜像按纯文本重建文档，格式退化为纯文本（XTextControl 的
 *                既有模型口径，本用例锁住防止误以为会跨编辑存活）。
 */
XQ_TEST(XPlainTextEdit, appendHtmlKeepsDocumentCharFormat)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XTextDocument* doc;
    const XTDFragment* frag;
    char* text;
    char* html;
    XQ_REQUIRE(pte != NULL);
    doc = XPlainTextEdit_document(pte);
    XQ_REQUIRE(doc != NULL);

    /* ① 首段 <b>：显示剥标签、文档片段保粗体（Qt 探针 fontWeight=700）。 */
    XPlainTextEdit_appendHtml(pte, "<b>bold</b>");
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "bold");
    XFree_System(text);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    frag = XTextDocument_fragment(doc, 0, 0);
    XQ_REQUIRE(frag != NULL);
    XQ_CHECK_MSG(frag->fmt.bold, "appendHtml 的 <b> 必须在文档层保留粗体");
    XQ_EQ_STR(XString_toUtf8(frag->text), "bold");

    /* ② 再追加 <i>：第一段格式不被抹掉（Qt 是文档追加，非纯文本重建）。 */
    XPlainTextEdit_appendHtml(pte, "<i>italic</i>");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 2);
    frag = XTextDocument_fragment(doc, 0, 0);
    XQ_REQUIRE(frag != NULL);
    XQ_CHECK_MSG(frag->fmt.bold, "第二次 appendHtml 不得抹掉既有粗体");
    frag = XTextDocument_fragment(doc, 1, 0);
    XQ_REQUIRE(frag != NULL);
    XQ_CHECK(frag->fmt.italic);
    XQ_CHECK(!frag->fmt.bold);

    /* ③ 同段多内联格式：u / s / font color 逐片段落地。 */
    XPlainTextEdit_appendHtml(
        pte, "<u>u</u><s>s</s><font color=\"#ff0000\">r</font>");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 3);
    frag = XTextDocument_fragment(doc, 2, 0);
    XQ_REQUIRE(frag != NULL);
    XQ_CHECK(frag->fmt.underline);
    frag = XTextDocument_fragment(doc, 2, 1);
    XQ_REQUIRE(frag != NULL);
    XQ_CHECK(frag->fmt.strikeOut);
    frag = XTextDocument_fragment(doc, 2, 2);
    XQ_REQUIRE(frag != NULL);
    XQ_CHECK_MSG(frag->fmt.fgColor == 0xFFFF0000u,
                 "font color=#ff0000 应落 ARGB 不透明红（实得 0x%08x）",
                 (unsigned)frag->fmt.fgColor);

    /* ④ 文档层投影与控件纯文本同文。 */
    text = XPlainTextEdit_toPlainText(pte);
    html = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(text != NULL && html != NULL);
    XQ_EQ_STR(text, html);
    XFree_System(text);
    XFree_System(html);

    /* ⑤ toHtml 导出保留字符格式（QTextDocumentFragment::toHtml 同口径）。 */
    html = XTextDocument_toHtml(doc);
    XQ_REQUIRE(html != NULL);
    XQ_CHECK_MSG(strstr(html, "<b>") != NULL, "toHtml 应导出粗体标签");
    XQ_CHECK_MSG(strstr(html, "<i>") != NULL, "toHtml 应导出斜体标签");
    XFree_System(html);

    /* ⑥ 锚点提取保持（既有控制器路径）。用独立控件，先铺一行非空文本，
       避开「空文档锚点 base 偏移」的既有边界。 */
    {
        XPlainTextEdit* pe2 = XPlainTextEdit_create(NULL, 0);
        XTextControl* ctl;
        XString* href;
        XQ_REQUIRE(pe2 != NULL);
        XPlainTextEdit_setPlainText(pe2, "head");
        XPlainTextEdit_appendHtml(pe2, "<a href=\"http://example.com\">link</a>");
        ctl = pe2->m_control;
        XQ_REQUIRE(ctl != NULL);
        /* 当前文本 "head\nlink"：link 占 [5, 9)，选中后查光标处锚点。 */
        XTextControl_setTextCursor(ctl, 9, 5, false);
        href = XTextControl_anchorAtCursor(ctl);
        XQ_REQUIRE(href != NULL);
        XQ_EQ_STR(XString_toUtf8(href), "http://example.com");
        XClassDelete((XClass*)href);
        XClassDelete((XClass*)pe2);
    }

    /* ⑦ 有界差异：随后明文追加 ⇒ 控制器镜像按纯文本重建文档，格式不再
       保留（XTextControl 的既有镜像口径，非 appendHtml 自身行为）。 */
    XPlainTextEdit_appendPlainText(pte, "plain");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 4);
    frag = XTextDocument_fragment(doc, 3, 0);
    XQ_REQUIRE(frag != NULL);
    XQ_CHECK_MSG(!frag->fmt.bold,
                 "明文编辑后文档镜像应为纯文本（有界差异口径）");

    /* ⑧ maximumBlockCount：追加后裁掉最旧块（Qt QPlainTextEditPrivate::
       append 的「临时关上限 → 追加 → 裁首块」口径），存活块格式保留。 */
    {
        XPlainTextEdit* pe3 = XPlainTextEdit_create(NULL, 0);
        XTextDocument* d3;
        XQ_REQUIRE(pe3 != NULL);
        XPlainTextEdit_setMaximumBlockCount(pe3, 2); /* 同时关闭撤销（Qt）。 */
        XPlainTextEdit_appendHtml(pe3, "<b>one</b>");
        XPlainTextEdit_appendHtml(pe3, "<i>two</i>");
        XPlainTextEdit_appendHtml(pe3, "<u>three</u>");
        XQ_EQ_I64(XPlainTextEdit_blockCount(pe3), 2);
        d3 = XPlainTextEdit_document(pe3);
        XQ_REQUIRE(d3 != NULL);
        XQ_EQ_I64(XTextDocument_blockCount(d3), 2);
        frag = XTextDocument_fragment(d3, 0, 0);
        XQ_REQUIRE(frag != NULL);
        XQ_CHECK_MSG(frag->fmt.italic, "裁剪后首块应是上一条（italic）");
        frag = XTextDocument_fragment(d3, 1, 0);
        XQ_REQUIRE(frag != NULL);
        XQ_CHECK_MSG(frag->fmt.underline, "末块应保留本次追加的下划线");
        XClassDelete((XClass*)pe3);
    }

    /* ⑨ 文档以空段结尾（setPlainText("a\n")）时 appendHtml 仍须新起一段
       （Qt QWidgetTextControlPrivate::append 的 `!doc->isEmpty()` 判据，
       qwidgettextcontrol.cpp:3240-3243；XTextDocument_appendHtml 只在末块
       非空时才另起新段 ⇒ 壳层补块边界）。 */
    {
        XPlainTextEdit* pe4 = XPlainTextEdit_create(NULL, 0);
        XTextDocument* d4;
        XQ_REQUIRE(pe4 != NULL);
        XPlainTextEdit_setPlainText(pe4, "a\n");
        XPlainTextEdit_appendHtml(pe4, "<b>b</b>");
        XQ_EQ_I64(XPlainTextEdit_blockCount(pe4), 3);
        d4 = XPlainTextEdit_document(pe4);
        XQ_REQUIRE(d4 != NULL);
        XQ_EQ_I64(XTextDocument_blockCount(d4), 3);
        frag = XTextDocument_fragment(d4, 2, 0);
        XQ_REQUIRE(frag != NULL);
        XQ_CHECK_MSG(frag->fmt.bold,
                     "空段结尾后追加的片段应在新段且保格式");
        XClassDelete((XClass*)pe4);
    }

    XClassDelete((XClass*)pte);
}
#endif /* XTEXTDOCUMENT_ON */

#if XTEXTDOCUMENT_ON
/**
 * [SP-04 2026-12-05] appendHtml 的表格结构与基础属性（矩阵 L4206；
 * 文档层真源=既有真解析器 XTextDocument_appendHtml）。
 *
 * 口径：
 *   - 文档层：表格**结构**（行列/合并）与基础属性（border/cellspacing/
 *     cellpadding/align、td bgcolor、colspan）保留——此前 appendHtml 的
 *     文档快照只保证字符格式，表格属性同样随真解析器落容器；
 *   - 显示层：仍走 XTextControl_appendHtml 的纯文本投影（Qt 的
 *     QPlainTextDocumentLayout 同样只按纯文本渲染，qplaintextedit.cpp:
 *     3068-3072 → qwidgettextcontrol.cpp:3237-3265）。
 * Qt 依据：qtexthtmlparser.cpp:1789-1834 + qtextdocumentfragment.cpp:
 * 990-1002/1044-1048；期望值经本机 Qt 6.8.0 offscreen 探针
 * （/tmp/qt68_html_probe）实测。
 * 子集边界（登记）：多次 appendHtml 的旧文档快照仍走 toHtml；表级
 * 基础属性/对齐/单元格底色 alpha/片段字距词距已按容器与片段真值导出
 * （B4A/B4B/B4C 2026-12-07），但导出面仍是 Qt HTML 子集（width/height、
 * thead/headerRowCount 等未导出）⇒ 子集外属性在后续追加时仍会退化——
 * 矩阵 L4206 注释②已登记同族差异。
 */
XQ_TEST(XPlainTextEdit, appendHtmlTableKeepsStructureAndAttributes)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XTDTableFormat tf;
    XTDCharFormat cf;
    char* text;

    XQ_REQUIRE(pte != NULL);
    doc = XPlainTextEdit_document(pte);
    XQ_REQUIRE(doc != NULL);
    XPlainTextEdit_setPlainText(pte, "head");
    XPlainTextEdit_appendHtml(
        pte,
        "<table border=\"2\" cellspacing=\"3\" cellpadding=\"5\""
        " align=\"center\"><tr><td bgcolor=\"#ff0000\" colspan=\"2\">A"
        "</td></tr><tr><td>B</td><td>C</td></tr></table>");
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &tf));
    XQ_EQ_I64(tf.border, 2);
    XQ_EQ_I64(tf.cellSpacing, 3);
    XQ_EQ_I64(tf.cellPadding, 5);
    XQ_EQ_I64(tf.alignment, (int)XTDAlignment_HCenter);
    XQ_CHECK(!XTextDocument_tableBorderCollapse(doc, 0));
    XQ_EQ_I64(XTextDocument_tableCellColumnSpan(doc, 0, 0, 0), 2);
    XQ_CHECK(XTextDocument_tableCellContinued(doc, 0, 0, 1));
    XQ_CHECK(XTextDocument_tableCellFormat(doc, 0, 0, 0, &cf));
    XQ_EQ_I64((int)cf.bgColor, (int)0xFFFF0000u);

    /* 显示投影：纯文本（不出现标签），表格文本在。 */
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_CHECK(strstr(text, "A") != NULL && strstr(text, "B") != NULL &&
             strstr(text, "C") != NULL);
    XQ_CHECK_MSG(strstr(text, "<table") == NULL,
                 "显示层应剥离标签（纯文本投影），实际=[%s]", text);
    XFree_System(text);
    text = XTextDocument_toPlainText(doc);
    XQ_REQUIRE(text != NULL);
    XQ_CHECK(strstr(text, "A") != NULL && strstr(text, "B") != NULL &&
             strstr(text, "C") != NULL);
    XFree_System(text);

    XClassDelete((XClass*)pte);
}
#endif /* XTEXTDOCUMENT_ON */

/* ==================== 块数上限裁剪的 blockCountChanged ==================== */

static int s_pteBlockCount;     /**< 最近一次 blockCountChanged 的块数。 */
static int s_pteBlockCountN;    /**< blockCountChanged 次数。 */

static void xpe_slotBlockCount(XObject* receiver, XVarList* args)
{
    (void)receiver;
    if (!args) return;
    XVarList_args_1(args, int, count);
    s_pteBlockCount = count;
    ++s_pteBlockCountN;
}

/**
 * @brief maximumBlockCount 裁剪后块数通知取最终值（Qt 同口径）。
 * @details Qt：`QTextDocumentPrivate::ensureMaximumBlockCount` 在自己的编辑块
 *          里 `cursor.removeSelectedText()`（qtextdocument_p.cpp:1694-1707），
 *          收尾 `finishEdit` 发 `blockCountChanged(最终块数)`（qtextdocument_p
 *          .cpp:1220-1223）——本机探针 `pte.setMaximumBlockCount(2)`（4 块）
 *          ⇒ blockCountChanged(2)；未超限的设置**零信号**。
 *          本库裁剪在壳层 `xpe_enforceMaxBlockCount` 完成，块数通知经
 *          XTextControl 的 blockCountChanged 转发，取值同样是裁剪后块数。
 */
XQ_TEST(XPlainTextEdit, blockCountChangedOnTrim)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    char* text;
    XQ_REQUIRE(pte != NULL);
    s_pteBlockCount = 0;
    s_pteBlockCountN = 0;
    XObject_connect((XObject*)pte,
                      (size_t)XPlainTextEdit_blockCountChanged_signal(NULL, 0),
                      (XObject*)pte, xpe_slotBlockCount,
                      XConnectionType_Direct);

    /* 装载：4 块 ⇒ blockCountChanged(4)。 */
    XPlainTextEdit_setPlainText(pte, "1\n2\n3\n4");
    XQ_EQ_I64(XPlainTextEdit_blockCount(pte), 4);
    XQ_EQ_I64(s_pteBlockCount, 4);
    XQ_CHECK(s_pteBlockCountN >= 1);

    /* 设置上限到 2：裁剪最旧两块 ⇒ blockCountChanged(2)（最终块数）。 */
    s_pteBlockCount = 0;
    s_pteBlockCountN = 0;
    XPlainTextEdit_setMaximumBlockCount(pte, 2);
    XQ_EQ_I64(XPlainTextEdit_blockCount(pte), 2);
    XQ_CHECK_MSG(s_pteBlockCountN == 1 && s_pteBlockCount == 2,
                 "裁剪应发一次 blockCountChanged(2)（实际 %d 次，末值 %d）",
                 s_pteBlockCountN, s_pteBlockCount);
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "3\n4");
    XFree_System(text);

    /* 上限放大到 5（不裁剪）⇒ 零通知（Qt 探针同口径）。 */
    s_pteBlockCount = 0;
    s_pteBlockCountN = 0;
    XPlainTextEdit_setMaximumBlockCount(pte, 5);
    XQ_EQ_I64(s_pteBlockCountN, 0);

    /* 追加一段使其超限：追加本身 + 裁剪仍以最终块数收尾（2）。 */
    s_pteBlockCount = 0;
    s_pteBlockCountN = 0;
    XPlainTextEdit_setMaximumBlockCount(pte, 2);
    XPlainTextEdit_appendPlainText(pte, "5");
    XQ_EQ_I64(XPlainTextEdit_blockCount(pte), 2);
    XQ_CHECK_MSG(s_pteBlockCount == 2,
                 "裁剪后末次 blockCountChanged 取最终块数 2（实际 %d）",
                 s_pteBlockCount);
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "4\n5");
    XFree_System(text);

    XClassDelete((XClass*)pte);
}

XQ_TEST(XPlainTextEdit, undoRedoReadOnlyAndFind)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    char* text;
    XQ_REQUIRE(pte != NULL);

    /* Qt 6.8.0 探针：setPlainText 之后光标停在**文首**
     * （textCursor().position()==0），不是文末 ⇒ 紧接着的
     * insertPlainText 从文首插入，得 "dabc"。 */
    XPlainTextEdit_setPlainText(pte, "abc");
    XQ_EQ_I64(XPlainTextEdit_textCursor(pte).x, 0);
    XQ_EQ_I64(XPlainTextEdit_textCursor(pte).y, 0);
    XPlainTextEdit_insertPlainText(pte, "d");
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "dabc");
    XFree_System(text);

    XPlainTextEdit_undo(pte);
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "abc");
    XFree_System(text);

    XPlainTextEdit_redo(pte);
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "dabc");
    XFree_System(text);

    /* 撤销开关往返（Qt undoRedoEnabled）。 */
    XPlainTextEdit_setUndoRedoEnabled(pte, false);
    XQ_CHECK(!XPlainTextEdit_isUndoRedoEnabled(pte));
    XPlainTextEdit_setUndoRedoEnabled(pte, true);
    XQ_CHECK(XPlainTextEdit_isUndoRedoEnabled(pte));

    /* 只读不拦程序化插入（qplaintextedit.cpp:2690-2694 无 readOnly 守卫）。
     * redo 后光标停在重做插入串尾（position 1）⇒ 插入结果是 "dZabc"
     * （Qt 6.8.0 实测：undo 后 0、redo 后 1、插入 Z 后 2）。 */
    XPlainTextEdit_setReadOnly(pte, true);
    XQ_CHECK(XPlainTextEdit_isReadOnly(pte));
    XPlainTextEdit_insertPlainText(pte, "Z");
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "dZabc");
    XFree_System(text);
    XPlainTextEdit_setReadOnly(pte, false);

    /* find：自当前选区尾向前查找（QTextDocument::find 起点口径），
       命中后选区即命中串；未命中返回 false。 */
    XPlainTextEdit_setPlainText(pte, "hello world");
    XPlainTextEdit_setTextCursor(pte, 0, 0);
    XQ_CHECK(XPlainTextEdit_find(pte, "world", 0));
    XQ_CHECK(XPlainTextEdit_hasSelectedText(pte));
    XQ_CHECK(!XPlainTextEdit_find(pte, "zzz", 0));

    XClassDelete((XClass*)pte);
}

/**
 * @brief 正则版 find（对标 QPlainTextEdit 继承的 QTextEdit::find(
 *        const QRegularExpression&, FindFlags)，qtextedit.h:132）。
 * @details 语义同 XTextEdit 用例（Qt 6.8.3 qtextdocument.cpp:1517-1560）：
 *          数字串正向/反向、FindCaseSensitively 覆盖 pattern 选项、
 *          FindWholeWords 两侧边界、非法 pattern 不命中。
 */
XQ_TEST(XPlainTextEdit, findRegexMatchesQtSemantics)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XPoint cur;
    XQ_REQUIRE(pte != NULL);

    XPlainTextEdit_setPlainText(pte, "a1 b22 c333");
    XPlainTextEdit_setTextCursor(pte, 0, 0);
    XQ_CHECK(XPlainTextEdit_findRegex(pte, "\\d+", 0));
    cur = XPlainTextEdit_textCursor(pte);
    XQ_EQ_I64(cur.x, 0);
    XQ_EQ_I64(cur.y, 2); /* "a1" */
    XQ_CHECK(XPlainTextEdit_findRegex(pte, "\\d+", 0));
    XQ_EQ_I64(XPlainTextEdit_textCursor(pte).y, 6); /* "b22" */
    /* 反向：自选区头（6）取起点 <6 的最后一个 ⇒ 1..2。 */
    XQ_CHECK(XPlainTextEdit_findRegex(pte, "\\d+",
                                      (int)XTDFindFlag_Backward));
    XQ_EQ_I64(XPlainTextEdit_textCursor(pte).y, 2);
    XQ_CHECK(!XPlainTextEdit_findRegex(pte, "\\d+",
                                       (int)XTDFindFlag_Backward));

    XPlainTextEdit_setPlainText(pte, "Ab ab");
    XPlainTextEdit_setTextCursor(pte, 0, 0);
    XQ_CHECK(XPlainTextEdit_findRegex(pte, "ab", 0)); /* 默认不区分。 */
    XQ_EQ_I64(XPlainTextEdit_textCursor(pte).y, 2);
    XPlainTextEdit_setTextCursor(pte, 0, 0);
    XQ_CHECK(XPlainTextEdit_findRegex(pte, "ab",
                                      (int)XTDFindFlag_CaseSensitively));
    XQ_EQ_I64(XPlainTextEdit_textCursor(pte).y, 5);

    XPlainTextEdit_setPlainText(pte, "cat scatter cat");
    XPlainTextEdit_setTextCursor(pte, 0, 0);
    XQ_CHECK(XPlainTextEdit_findRegex(pte, "cat",
                                      (int)XTDFindFlag_WholeWords));
    XQ_EQ_I64(XPlainTextEdit_textCursor(pte).y, 3);
    XQ_CHECK(XPlainTextEdit_findRegex(pte, "cat",
                                      (int)XTDFindFlag_WholeWords));
    XQ_EQ_I64(XPlainTextEdit_textCursor(pte).y, 15);

    XPlainTextEdit_setTextCursor(pte, 0, 0);
    XQ_CHECK(!XPlainTextEdit_findRegex(pte, "(", 0));
    XQ_CHECK(!XPlainTextEdit_findRegex(pte, "", 0));
    XQ_CHECK(!XPlainTextEdit_findRegex(NULL, "cat", 0));

    XClassDelete((XClass*)pte);
}

XQ_TEST(XPlainTextEdit, printIsNoOpAndCursorRoundTrip)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    char* text;
    XRect rect;
    XPoint pos;
    XQ_REQUIRE(pte != NULL);

    XPlainTextEdit_setPlainText(pte, "line0\nline1");
    /* print 空承载：Qt 有该接口（qplaintextedit.h:148），本库无分页打印
       基础设施，调用不得改变文档内容、不得解引用 printer。 */
    XPlainTextEdit_print(pte, NULL);
    XPlainTextEdit_print(pte, (void*)pte);
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "line0\nline1");
    XFree_System(text);

    /* 光标行列往返（文本坐标，行内 UTF-8 字节列）。 */
    XPlainTextEdit_setTextCursor(pte, 1, 2);
    XQ_CHECK(XPlainTextEdit_textCursor(pte).x == 1);
    XQ_CHECK(XPlainTextEdit_textCursor(pte).y == 2);

    /* cursorRect 与 cursorForPosition 同一坐标系（往返命中同一行）。 */
    rect = XPlainTextEdit_cursorRect(pte);
    XQ_CHECK(rect.width > 0 && rect.height > 0);
    pos.x = rect.x;
    pos.y = rect.y;
    XQ_EQ_I64(XPlainTextEdit_cursorForPosition(pte, &pos).x, 1);

    XClassDelete((XClass*)pte);
}

/** @brief centerCursor 的居中动作（P0-29）与两参输入法查询（P3-06）。 */
XQ_TEST(XPlainTextEdit, centerCursorAndInputMethodQuery)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XScrollBar* vsb;
    XRect cursorRect;
    int viewportH;
    int firstValue;
    XQ_REQUIRE(pte != NULL);

    XWidget_setGeometry((XWidget*)pte, 0, 0, 200, 120);
    XPlainTextEdit_setPlainText(pte,
                                "l0\nl1\nl2\nl3\nl4\nl5\nl6\nl7\nl8\nl9\n"
                                "l10\nl11\nl12\nl13\nl14\nl15\nl16\nl17\n"
                                "l18\nl19");
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)pte);
    XQ_REQUIRE(vsb != NULL);
    /* 直接建立竖向滚动范围：居中判定只依赖「光标矩形 + 视口高 + 滚动条」，
       不依赖滚动区的自动量测（离屏无窗口时量测未必发生）。 */
    XScrollBar_setRange(vsb, 0, 800);
    XScrollBar_setValue(vsb, 0);

    /* centerCursor：把光标所在行竖向居中（Qt 的 ensureVisible(pos,
       center=true, forceCenter=true)）。 */
    XPlainTextEdit_setTextCursor(pte, 10, 0);
    XPlainTextEdit_centerCursor(pte);
    firstValue = XScrollBar_value(vsb);
    XQ_CHECK_MSG(firstValue > 0, "居中应向下滚动（实际 value=%d）", firstValue);
    cursorRect = XPlainTextEdit_cursorRect(pte);
    viewportH = XWidget_height((XWidget*)pte);
    {
        int delta = cursorRect.y + cursorRect.height / 2 - viewportH / 2;
        XQ_CHECK_MSG(delta >= -1 && delta <= 1,
                     "光标行中心应对齐视口中心（差 %d，rect.y=%d h=%d vh=%d）",
                     delta, cursorRect.y, cursorRect.height, viewportH);
    }
    /* 回到第 0 行再居中：滚动值钳位到 0（Qt 同：不能滚到负值）。 */
    XPlainTextEdit_setTextCursor(pte, 0, 0);
    XPlainTextEdit_centerCursor(pte);
    XQ_EQ_I64(XScrollBar_value(vsb), 0);
    /* NULL 安全（Qt 成员函数在空对象上不适用；本库按「NULL 无操作」）。 */
    XPlainTextEdit_centerCursor(NULL);

#if XINPUTMETHOD_ON
    {
        XVariant* var;
        XVariant* arg;
        int32_t pos = 3;
        bool enabled = false;
        int32_t absolute = -1;
        int32_t col = -1;
        char beforePlain[128];
        char beforeArg[128];
        XPointF pt;

        beforePlain[0] = '\0';
        beforeArg[0] = '\0';

        /* 无 argument：与单参虚槽同语义（ImEnabled = 可编辑）。 */
        var = XPlainTextEdit_inputMethodQuery_2(
            pte, (int)XInputMethodQuery_ImEnabled, NULL);
        XQ_CHECK_PTR(var);
        if (var) {
            if (XVariant_dataSize(var) == sizeof(bool) && XVariant_data(var))
                XMemcpy(&enabled, XVariant_data(var), sizeof(enabled));
            XQ_CHECK(enabled);
            XClassDelete((XClass*)var);
        }

        /* Int32 argument：ImAbsolutePosition 回该文档位置（透传查询口）。 */
        arg = XVariant_create(&pos, sizeof(pos), XVariantType_Int32);
        XQ_CHECK_PTR(arg);
        var = XPlainTextEdit_inputMethodQuery_2(
            pte, (int)XInputMethodQuery_ImAbsolutePosition, arg);
        XQ_CHECK_PTR(var);
        if (var) {
            if (XVariant_dataSize(var) == sizeof(absolute) &&
                XVariant_data(var))
                XMemcpy(&absolute, XVariant_data(var), sizeof(absolute));
            XQ_EQ_I64(absolute, 3);
            XClassDelete((XClass*)var);
        }
        if (arg) XClassDelete((XClass*)arg);

        /* User/XPointF argument：按 FuzzyHit 换成文档位置（Qt 的
           cursorForPosition 口径）；(0,0) 落在文首 ⇒ ImCursorPosition 的
           行内列号 0。 */
        pt.x = 0.0f;
        pt.y = 0.0f;
        arg = XVariant_create(&pt, sizeof(pt), XVariantType_User);
        XQ_CHECK_PTR(arg);
        var = XPlainTextEdit_inputMethodQuery_2(
            pte, (int)XInputMethodQuery_ImCursorPosition, arg);
        XQ_CHECK_PTR(var);
        if (var) {
            if (XVariant_dataSize(var) == sizeof(col) && XVariant_data(var))
                XMemcpy(&col, XVariant_data(var), sizeof(col));
            XQ_EQ_I64(col, 0);
            XClassDelete((XClass*)var);
        }
        if (arg) XClassDelete((XClass*)arg);

        /* 文本族查询**不消费** argument（控制器把 argument 当长度上限，
           传位置会错义）：传 Int32=0 与不传 argument 结果必须一致。 */
        XPlainTextEdit_setTextCursor(pte, 1, 2);
        var = XPlainTextEdit_inputMethodQuery_2(
            pte, (int)XInputMethodQuery_ImTextBeforeCursor, NULL);
        if (var) {
            const XString* s = XString_fromVariant_const(var);
            const char* utf8 = s ? XString_toUtf8(s) : NULL;
            if (utf8)
                strncpy(beforePlain, utf8, sizeof(beforePlain) - 1u);
            XClassDelete((XClass*)var);
        }
        {
            int32_t zero = 0;
            arg = XVariant_create(&zero, sizeof(zero), XVariantType_Int32);
            var = XPlainTextEdit_inputMethodQuery_2(
                pte, (int)XInputMethodQuery_ImTextBeforeCursor, arg);
            if (var) {
                const XString* s = XString_fromVariant_const(var);
                const char* utf8 = s ? XString_toUtf8(s) : NULL;
                if (utf8) strncpy(beforeArg, utf8, sizeof(beforeArg) - 1u);
                XClassDelete((XClass*)var);
            }
            if (arg) XClassDelete((XClass*)arg);
        }
        XQ_EQ_STR(beforeArg, beforePlain);
        XQ_CHECK_MSG(beforePlain[0] != '\0',
                     "光标前文本应非空（line1 col2 之前至少有 'l1'）");
    }
#endif /* XINPUTMETHOD_ON */

    XClassDelete((XClass*)pte);
}

#if XTEXTDOCUMENT_ON
/**
 * @brief setDocument 不接管外部文档（P0-28 的壳侧契约，与 Qt 同）。
 * @details 外部文档换入后：document() 回文档本体、纯文本镜像进行模型；
 *          再换入第二个文档时第一个**不得**被控制器释放（所有权仍在
 *          调用方，本用例末尾显式释放两个文档验证无二次删除）；传 NULL
 *          回退控制器自建的内部文档。
 */
XQ_TEST(XPlainTextEdit, setDocumentDoesNotOwnExternalDoc)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XTextDocument* doc1 = XTextDocument_create();
    XTextDocument* doc2 = XTextDocument_create();
    char* text;
    XQ_REQUIRE(pte != NULL && doc1 != NULL && doc2 != NULL);

    XTextDocument_setPlainText(doc1, "ext doc");
    XPlainTextEdit_setDocument(pte, doc1);
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "ext doc");
    XFree_System(text);
    XQ_CHECK(XPlainTextEdit_document(pte) == doc1);

    /* 换入第二个外部文档：第一个不被释放（可继续安全访问）。 */
    XTextDocument_setPlainText(doc2, "second");
    XPlainTextEdit_setDocument(pte, doc2);
    XQ_CHECK(XPlainTextEdit_document(pte) == doc2);
    XQ_EQ_I64(XTextDocument_blockCount(doc1), 1);
    XQ_EQ_I64(XTextDocument_characterCount(doc1), 8); /* "ext doc"+分隔符。 */
    text = XPlainTextEdit_toPlainText(pte);
    XQ_REQUIRE(text != NULL);
    XQ_EQ_STR(text, "second");
    XFree_System(text);

    /* setDocument(NULL)：回退内部默认文档（既不是 doc1 也不是 doc2）。 */
    XPlainTextEdit_setDocument(pte, NULL);
    XQ_CHECK(XPlainTextEdit_document(pte) != NULL);
    XQ_CHECK(XPlainTextEdit_document(pte) != doc1);
    XQ_CHECK(XPlainTextEdit_document(pte) != doc2);

    /* 外部文档归调用方：这里释放即验证控制器没有持有/二次释放
       （泄漏门 + 双重释放都会在此炸出）。 */
    XClassDelete((XClass*)doc1);
    XClassDelete((XClass*)doc2);
    XClassDelete((XClass*)pte);
}
#endif /* XTEXTDOCUMENT_ON */

XQ_TEST(XPlainTextEdit, parentChild)
{
    XWidget* parent = XWidget_create(NULL, 0);
    XPlainTextEdit* pte;
    XQ_REQUIRE(parent != NULL);
    pte = XPlainTextEdit_create(parent, 0);
    XQ_REQUIRE(pte != NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)pte) == parent);
    XQ_EQ_I64(XPlainTextEdit_blockCount(pte), 1);
    XClassDelete((XClass*)parent);
}

/**
 * @brief      交互标志与只读互锁（Qt 口径：标志是唯一事实源）。
 * @details    对标 Qt 6.8：
 *             - 缺省 `Qt::TextEditorInteraction`（qwidgettextcontrol.cpp:98）
 *               ⇒ 可编辑 + 可选；本库对应组合 = TextEditorInteraction |
 *               TextEditable（**X 的 TextEditorInteraction 位组合含 Links
 *               位**，与 Qt 的 19 不同 ⇒ 本库缺省 0x1B）。
 *             - `setTextInteractionFlags` **原样存**（qplaintextedit.cpp:
 *               2633-2637）⇒ 显式 `Qt::NoTextInteraction`(0) 生效（零交互）、
 *               且因缺 TextEditable 位 ⇒ isReadOnly 变 true。
 *             - `setReadOnly` **改写标志**（只读 ⇒ TextSelectableByMouse；
 *               否则 ⇒ 可编辑组合，qplaintextedit.cpp:2606-2618）⇒ getter
 *               回读得到的是改写后的值。
 * @note       〔2026-11-21 主线程 Qt 对齐〕此前本库把 flags==0 回落成默认
 *             组合、并由「非只读补 TextEditable」维持可编辑 ⇒ 显式
 *             NoTextInteraction 无效、只读形同虚设。
 */
XQ_TEST(XPlainTextEdit, interactionFlagsCoupleWithReadOnly)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XQ_REQUIRE(pte != NULL);

    /* 缺省：可编辑 + 可选（TextEditorInteraction|TextEditable = 0x1B）。 */
    XQ_EQ_I64(XPlainTextEdit_textInteractionFlags(pte), 0x1B);
    XQ_CHECK(!XPlainTextEdit_isReadOnly(pte));

    /* 显式 NoTextInteraction(0) ⇒ 原样生效（此前被「回落默认组合」吞掉）。 */
    XPlainTextEdit_setTextInteractionFlags(pte, 0);
    XQ_EQ_I64(XPlainTextEdit_textInteractionFlags(pte), 0);
    XQ_CHECK(XPlainTextEdit_isReadOnly(pte));

    /* 只选不可编辑（TextSelectableByMouse=1）⇒ 缺 TextEditable ⇒ 只读。 */
    XPlainTextEdit_setTextInteractionFlags(pte, 1);
    XQ_EQ_I64(XPlainTextEdit_textInteractionFlags(pte), 1);
    XQ_CHECK(XPlainTextEdit_isReadOnly(pte));

    /* setReadOnly 改写标志：只读 ⇒ 1（只可选）；解除 ⇒ 可编辑组合。 */
    XPlainTextEdit_setTextInteractionFlags(pte, 0x1B);
    XPlainTextEdit_setReadOnly(pte, true);
    XQ_EQ_I64(XPlainTextEdit_textInteractionFlags(pte), 1);
    XQ_CHECK(XPlainTextEdit_isReadOnly(pte));
    XPlainTextEdit_setReadOnly(pte, false);
    XQ_EQ_I64(XPlainTextEdit_textInteractionFlags(pte), 0x1B);
    XQ_CHECK(!XPlainTextEdit_isReadOnly(pte));

    XClassDelete((XClass*)pte);
}

/**
 * @brief      appendPlainText 在底部时追加后滚到底（Qt 的「日志窗口」语义）。
 * @details    对标 Qt QPlainTextEdit::appendPlainText（qplaintextedit.cpp:
 *             2985-3045 → QPlainTextEditPrivate::append）：追加前若**已在
 *             底部**（atBottom）则追加后 `d->vbar->setValue(
 *             d->vbar->maximum())` ⇒ 新追加的行始终可见（Qt 文档明说这是
 *             日志窗口的用法，:1073-1076）。此前本库只插入不滚动 ⇒ 追加的
 *             内容落在视口外看不见。
 */
XQ_TEST(XPlainTextEdit, appendPlainTextScrollsToBottomWhenAtBottom)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XScrollBar* vsb;
    XQ_REQUIRE(pte != NULL);
    XWidget_setGeometry((XWidget*)pte, 0, 0, 120, 40);
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)pte);
    XQ_REQUIRE(vsb != NULL);

    /* 20 行 ⇒ 内容溢出视口（滚动范围 > 0）。 */
    XPlainTextEdit_setPlainText(pte, "l0\nl1\nl2\nl3\nl4\nl5\nl6\nl7\nl8\nl9\n"
                                    "l10\nl11\nl12\nl13\nl14\nl15\nl16\nl17\nl18\nl19");
    XQ_CHECK(XScrollBar_maximum(vsb) > 0);

    /* 已在底部 ⇒ 追加后仍停在底部（值 == 最大值）。 */
    XScrollBar_setValue(vsb, XScrollBar_maximum(vsb));
    XPlainTextEdit_appendPlainText(pte, "tail\n");
    XQ_EQ_I64(XScrollBar_value(vsb), XScrollBar_maximum(vsb));

    /* 不在底部（滚到顶）⇒ 追加**不**抢滚动位置。 */
    XScrollBar_setValue(vsb, 0);
    XPlainTextEdit_appendPlainText(pte, "more\n");
    XQ_EQ_I64(XScrollBar_value(vsb), 0);

    /* 追加内容确实进了文档（块数增加）。 */
    XQ_CHECK(XPlainTextEdit_blockCount(pte) > 20);
    XClassDelete((XClass*)pte);
}

/**
 * @brief      zoomIn/zoomOut 的零值/负值/越界口径（Qt 口径）。
 * @details    对标 Qt QPlainTextEdit::zoomInF（qplaintextedit.cpp:2366-2376）
 *             与 QTextEdit::zoomInF（qtextedit.cpp:2418-2428）：
 *             `if (range == 0) return; newSize = pointSizeF + range;
 *             if (newSize <= 0) return;` ⇒ ① range=0 **不动**；② 负值照加
 *             （zoomIn(-2) 是**缩小**）；③ 结果 ≤0 ⇒ **整体不动**（不是钳到
 *             1pt）。zoomOut(range) 走 zoomInF(-range)。
 *             此前本库把 range≤0 一律当 1 ⇒ zoomIn(0) 反而放大 1pt、
 *             zoomIn(-5) 也放大；XPlainTextEdit 侧则是减到 ≤0 钳成 1pt。
 */
XQ_TEST(XPlainTextEdit, zoomSemanticsMatchQt)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XFont font;
    int base;
    XQ_REQUIRE(pte != NULL);
    font = XWidget_font((XWidget*)pte);
    base = XFont_pointSize(&font);
    if (base <= 0) base = 10;

    /* range=0 ⇒ 不动。 */
    XPlainTextEdit_zoomIn(pte, 0);
    font = XWidget_font((XWidget*)pte);
    XQ_EQ_I64(XFont_pointSize(&font), base);

    /* 负值 ⇒ 缩小（Qt：pointSizeF + range）。 */
    XPlainTextEdit_zoomIn(pte, -2);
    font = XWidget_font((XWidget*)pte);
    XQ_EQ_I64(XFont_pointSize(&font), base - 2);

    /* 正值 ⇒ 放大。 */
    XPlainTextEdit_zoomIn(pte, 3);
    font = XWidget_font((XWidget*)pte);
    XQ_EQ_I64(XFont_pointSize(&font), base + 1);

    /* 减到 ≤0 ⇒ 整体不动（保持原值，不是钳到 1pt）。 */
    XPlainTextEdit_zoomOut(pte, base + 100);
    font = XWidget_font((XWidget*)pte);
    XQ_EQ_I64(XFont_pointSize(&font), base + 1);

    XClassDelete((XClass*)pte);
}

/* ==================== loadResource 虚槽（2026-11-21 开放） ================ */

/* 派生纯文本编辑器：重载 loadResource 虚槽（对标 Qt
 * `virtual QVariant loadResource(int, const QUrl&)`，
 * qplaintextedit.h:121）。〔2026-11-21 开放〕此前该入口是普通函数、不在
 * 虚表 ⇒ 派生编辑器无法提供自己的资源来源（矩阵 §2「能力面缺口」）。 */
XCLASS_DEFINE_BEGING(XQResourcePlainTextEdit)
XCLASS_DEFINE_EXTEND_END(XQResourcePlainTextEdit, XPlainTextEdit)

typedef struct XQResourcePlainTextEdit
{
    XPlainTextEdit m_base;
} XQResourcePlainTextEdit;

/** @brief 派生实现被调次数（证明分派真的落到派生实现）。 */
static int g_xqPteResCalls;
/** @brief 派生实现是否回落父类口径（true ⇒ 走 XClass_Parent）。 */
static bool g_xqPteResFallback;

static XVariant* xqResourcePlainTextEdit_loadResource(XPlainTextEdit* self,
                                                       int type,
                                                       const char* name)
{
    (void)type;
    (void)name;
    ++g_xqPteResCalls;
    if (g_xqPteResFallback) {
        /* 父类回落：XClass_Parent 查**基类虚表槽**（不经对象虚表）。 */
        return XClass_Parent(
            XPlainTextEdit, EXPlainTextEdit_LoadResource,
            XVariant* (*)(XPlainTextEdit*, int, const char*))(self, type,
                                                             name);
    }
    return XString_toVariant_utf8("xq-resource");
}

static void xqResourcePlainTextEdit_deinit(XQResourcePlainTextEdit* self)
{
    if (!self) return;
    XClass_Parent(XPlainTextEdit, EXClass_Deinit,
                  void (*)(XPlainTextEdit*))(&self->m_base);
}

/* 命名必须与 XClassSetVtable(XQResourcePlainTextEdit) 展开的符号逐字一致。 */
static XVtable* XQResourcePlainTextEdit_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XQResourcePlainTextEdit)
    XVTABLE_INHERIT_XCLASS(XPlainTextEdit);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit,
                             xqResourcePlainTextEdit_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXPlainTextEdit_LoadResource,
                             xqResourcePlainTextEdit_loadResource);
    return XVTABLE_DEFAULT;
}

static void xqResourcePlainTextEdit_init(XQResourcePlainTextEdit* self)
{
    if (!self) return;
    XPlainTextEdit_init(&self->m_base, NULL, 0);
    XClassSetVtable(self, XQResourcePlainTextEdit);
}

/**
 * @brief      loadResource 是**虚槽**（派生编辑器可覆写）且缺省口径不变。
 * @details    对标 Qt `virtual QVariant loadResource(int, const QUrl&)`
 *             （qplaintextedit.h:121；Qt 缺省恒返回无效 QVariant，
 *             qplaintextedit.cpp:1832-1837）：
 *             - 基类缺省：委托控制器 loadResource，恒返回 NULL（平铺模型
 *               无资源存储，等价 Qt 的无效 QVariant）；
 *             - 派生覆写后经 `XPlainTextEdit_loadResource` 分派**生效**
 *               （返回值与副作用可观测）。
 * @note       〔2026-11-21 开放〕本用例锁住「槽已注册 + 覆写生效 +
 *               父类回落可用 + 缺省不变」四件事。
 */
XQ_TEST(XPlainTextEdit, loadResourceIsVirtual)
{
    XPlainTextEdit* base = XPlainTextEdit_create(NULL, 0);
    XQResourcePlainTextEdit derived;
    XVariant* res;
    XQ_REQUIRE(base != NULL);

    /* ① 槽已注册（能力面：派生可覆写）。 */
    XQ_CHECK(XClassGetVirtualFunc(base, EXPlainTextEdit_LoadResource,
                                  XVariant*) != NULL);
    /* ② 基类缺省口径不变：恒 NULL（等价 Qt 的无效 QVariant）。 */
    XQ_CHECK(XPlainTextEdit_loadResource(base, 0, "r") == NULL);

    /* ③ 派生覆写经公开入口分派生效：返回自己的资源变体 + 计数递增。 */
    xqResourcePlainTextEdit_init(&derived);
    g_xqPteResCalls = 0;
    g_xqPteResFallback = false;
    res = XPlainTextEdit_loadResource(&derived.m_base, 0, "r");
    XQ_CHECK(res != NULL);
    XQ_EQ_I64(g_xqPteResCalls, 1);
    if (res) {
        const XString* text = XString_fromVariant_const(res);
        XQ_CHECK(text != NULL);
        if (text) XQ_EQ_STR(XString_toUtf8(text), "xq-resource");
        XClassDelete((XClass*)res);
    }

    /* ④ 父类回落可用：派生槽内 XClass_Parent 回到基类缺省（恒 NULL）。 */
    g_xqPteResFallback = true;
    res = XPlainTextEdit_loadResource(&derived.m_base, 0, "r");
    XQ_EQ_I64(g_xqPteResCalls, 2);
    XQ_CHECK(res == NULL);
    if (res) XClassDelete((XClass*)res);
    XClassDeinit((XClass*)&derived);

    XClassDelete((XClass*)base);
}

#if XTEXTDOCUMENT_ON
/* 与 XTextEditCharFormatProp 同值（0x01/0x02/0x04）：本用例不引 Widget 层
   XTextEdit.h，按已登记契约值断言位集投影。 */
#define XQ_PTE_FMT_BOLD      0x01
#define XQ_PTE_FMT_ITALIC    0x02
#define XQ_PTE_FMT_UNDERLINE 0x04

/**
 * @brief      mergeCurrentCharFormat 的真格式合并（对标 Qt 逐属性
 *             hasProperty 合并）。
 * @details    Qt：QPlainTextEdit::mergeCurrentCharFormat(const QTextCharFormat&)
 *             （qplaintextedit.cpp:2653-2657）→ QWidgetTextControl::
 *             mergeCurrentCharFormat（qwidgettextcontrol.cpp:3082-3086）→
 *             QTextFormat::merge（qtextformat.cpp:940-965：只遍历 modifier
 *             已置属性［= hasProperty 为真，XTextFormat.h:337］，冲突
 *             modifier 优先）。本锁五件事：
 *             ① merge({family, pointSize, foreground}) 后三属性回读同值，
 *                未置键（weight/italic/underline）不出现；
 *             ② 空格式 merge 不改状态（属性条数与全部取值不变）；
 *             ③ Bold 可被显式 Normal 覆盖（显式缺省值也是「已置属性」），
 *                且覆盖过程不清掉族名/字号/前景等无关键；
 *             ④ setCurrentCharFormatEx 是**整体替换**（旧键清空）；
 *             ⑤ 旧 int 口仍是 Bold/Italic/Underline 便捷映射（合并方向 +
 *                投影与格式状态同源）。
 */
XQ_TEST(XPlainTextEdit, mergeCurrentCharFormatProperties)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XTextCharFormat modifier = XTextCharFormat_make();
    XTextCharFormat bold = XTextCharFormat_make();
    XTextCharFormat read = XTextCharFormat_make();
    XQ_REQUIRE(pte != NULL);

    /* 初态：空字符格式（无任何属性键），位集 0。 */
    XPlainTextEdit_currentCharFormatEx(pte, &read);
    XQ_EQ_I64(XTextFormat_propertyCount(&read), 0);
    XQ_EQ_I64(XPlainTextEdit_currentCharFormat(pte), 0);

    /* ① merge({family, pointSize, foreground}) → 三属性回读同值。 */
    XTextCharFormat_setFontFamily(&modifier, "DejaVu Sans");
    XTextCharFormat_setFontPointSize(&modifier, 14.0);
    XTextCharFormat_setForeground(&modifier, 0xFF112233u);
    XPlainTextEdit_mergeCurrentCharFormatEx(pte, &modifier);
    XPlainTextEdit_currentCharFormatEx(pte, &read);
    XQ_EQ_STR(XTextCharFormat_fontFamily(&read), "DejaVu Sans");
    XQ_CHECK(XTextCharFormat_fontPointSize(&read) == 14.0);
    XQ_EQ_I64((long long)XTextCharFormat_foreground(&read), 0xFF112233);
    /* 未置键不出现（只复制 hasProperty 为真的键）。 */
    XQ_CHECK(!XTextFormat_hasProperty(&read, XTextFormatProperty_FontWeight));
    XQ_CHECK(!XTextFormat_hasProperty(&read, XTextFormatProperty_FontItalic));
    XQ_CHECK(!XTextFormat_hasProperty(
        &read, XTextFormatProperty_TextUnderlineStyle));
    XQ_EQ_I64(XPlainTextEdit_currentCharFormat(pte), 0);

    /* ② 空格式 merge 不改状态（属性条数与取值均不变）。 */
    {
        XTextCharFormat empty = XTextCharFormat_make();
        XPlainTextEdit_mergeCurrentCharFormatEx(pte, &empty);
        XPlainTextEdit_currentCharFormatEx(pte, &read);
        XQ_EQ_I64(XTextFormat_propertyCount(&read), 3);
        XQ_EQ_STR(XTextCharFormat_fontFamily(&read), "DejaVu Sans");
        XQ_CHECK(XTextCharFormat_fontPointSize(&read) == 14.0);
        XQ_EQ_I64((long long)XTextCharFormat_foreground(&read), 0xFF112233);
        XTextFormat_deinit(&empty);
    }

    /* ③ Bold 可被显式 Normal 覆盖（显式缺省值算已置属性）。 */
    XTextCharFormat_setFontWeight(&bold, (int)XFont_Bold);
    XPlainTextEdit_mergeCurrentCharFormatEx(pte, &bold);
    XPlainTextEdit_currentCharFormatEx(pte, &read);
    XQ_EQ_I64(XTextCharFormat_fontWeight(&read), (int)XFont_Bold);
    XQ_EQ_I64(XPlainTextEdit_currentCharFormat(pte), XQ_PTE_FMT_BOLD);
    XTextCharFormat_setFontWeight(&bold, (int)XFont_Normal);
    XPlainTextEdit_mergeCurrentCharFormatEx(pte, &bold);
    XPlainTextEdit_currentCharFormatEx(pte, &read);
    XQ_EQ_I64(XTextCharFormat_fontWeight(&read), (int)XFont_Normal);
    XQ_EQ_I64(XPlainTextEdit_currentCharFormat(pte), 0);
    /* 覆盖只碰 weight：族名/字号/前景保持。 */
    XQ_EQ_STR(XTextCharFormat_fontFamily(&read), "DejaVu Sans");
    XQ_CHECK(XTextCharFormat_fontPointSize(&read) == 14.0);
    XQ_EQ_I64((long long)XTextCharFormat_foreground(&read), 0xFF112233);

    /* ④ setCurrentCharFormatEx 是替换：只留新格式的键。 */
    {
        XTextCharFormat italicOnly = XTextCharFormat_make();
        XTextCharFormat_setFontItalic(&italicOnly, true);
        XPlainTextEdit_setCurrentCharFormatEx(pte, &italicOnly);
        XPlainTextEdit_currentCharFormatEx(pte, &read);
        XQ_EQ_I64(XTextFormat_propertyCount(&read), 1);
        XQ_CHECK(!XTextFormat_hasProperty(
            &read, XTextFormatProperty_FontFamilies));
        XQ_CHECK(XTextCharFormat_fontItalic(&read));
        XQ_EQ_I64(XPlainTextEdit_currentCharFormat(pte), XQ_PTE_FMT_ITALIC);
        XTextFormat_deinit(&italicOnly);
    }

    /* ⑤ 旧 int 口是三位便捷映射（合并方向 + 投影与格式状态同源）。 */
    XPlainTextEdit_setCurrentCharFormat(pte, 0);
    XPlainTextEdit_mergeCurrentCharFormat(pte, XQ_PTE_FMT_BOLD);
    XQ_EQ_I64(XPlainTextEdit_currentCharFormat(pte), XQ_PTE_FMT_BOLD);
    XPlainTextEdit_currentCharFormatEx(pte, &read);
    XQ_EQ_I64(XTextCharFormat_fontWeight(&read), (int)XFont_Bold);
    XPlainTextEdit_mergeCurrentCharFormat(pte, XQ_PTE_FMT_UNDERLINE);
    XQ_EQ_I64(XPlainTextEdit_currentCharFormat(pte),
              XQ_PTE_FMT_BOLD | XQ_PTE_FMT_UNDERLINE);
    XPlainTextEdit_currentCharFormatEx(pte, &read);
    XQ_CHECK(XTextCharFormat_fontUnderline(&read));
    XQ_EQ_I64(XTextCharFormat_fontWeight(&read), (int)XFont_Bold);

    XTextFormat_deinit(&read);
    XTextFormat_deinit(&modifier);
    XTextFormat_deinit(&bold);
    XClassDelete((XClass*)pte);
}
#endif /* XTEXTDOCUMENT_ON */

/* ==================== 第七波 SHELL 三差距回归锁 ====================
 * ① QPlainTextEdit::cursorRect(const QTextCursor&) 窄化为 (行,列) 入口；
 * ② anchorAt 的视口→内容平移 + ExactHit（字形间隙/文本左侧不误命中）；
 * ③ createStandardContextMenu(const QPoint&) 的带位置动作灰化。
 * Qt 原文：qplaintextedit.cpp:1377-1390（anchorAt）、:2404-2408（menu）、
 *          :2424-2433（cursorRect(cursor)，NULL -> 空矩形）。 */

XQ_TEST(XPlainTextEdit, cursorRectAtPositionAndViewport)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XScrollBar* vsb;
    XRect rAt;
    XRect rCur;
    XRect z;
    int yBefore;
    XQ_REQUIRE(pte != NULL);

    XPlainTextEdit_setPlainText(pte, "alpha\nbeta\ngamma");
    /* 当前光标停在 line 2：带位置版必须按 (line,col) 取值，不能读当前光标。 */
    XPlainTextEdit_setTextCursor(pte, 2, 0);
    rCur = XPlainTextEdit_cursorRect(pte);
    rAt = XPlainTextEdit_cursorRectAt(pte, 1, 2);
    XQ_CHECK_MSG(rAt.width > 0 && rAt.height > 0,
                 "指定位置光标矩形应有正宽高（w=%d h=%d）",
                 rAt.width, rAt.height);
    XQ_CHECK_MSG(!(rAt.x == rCur.x && rAt.y == rCur.y),
                 "带位置版不得返回当前光标矩形（(%d,%d) vs (%d,%d)）",
                 rAt.x, rAt.y, rCur.x, rCur.y);
    yBefore = rAt.y;

    /* 与「把当前光标设到同一 (line,col) 后读无参版」逐项一致。 */
    XPlainTextEdit_setTextCursor(pte, 1, 2);
    rCur = XPlainTextEdit_cursorRect(pte);
    XQ_EQ_I64(rAt.x, rCur.x);
    XQ_EQ_I64(rAt.y, rCur.y);
    XQ_EQ_I64(rAt.width, rCur.width);
    XQ_EQ_I64(rAt.height, rCur.height);

    /* 越界 / NULL 返回零矩形（不伪装成文首光标）。 */
    z = XPlainTextEdit_cursorRectAt(pte, -1, 0);
    XQ_CHECK(z.x == 0 && z.y == 0 && z.width == 0 && z.height == 0);
    z = XPlainTextEdit_cursorRectAt(pte, 99, 0);
    XQ_CHECK(z.x == 0 && z.y == 0 && z.width == 0 && z.height == 0);
    z = XPlainTextEdit_cursorRectAt(NULL, 0, 0);
    XQ_CHECK(z.x == 0 && z.y == 0 && z.width == 0 && z.height == 0);

    /* 视口平移与无参版同口径：滚动值扣在输出 y 上。 */
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)pte);
    XQ_REQUIRE(vsb != NULL);
    XScrollBar_setRange(vsb, 0, 10000);
    XScrollBar_setValue(vsb, 40);
    rAt = XPlainTextEdit_cursorRectAt(pte, 1, 2);
    XQ_EQ_I64(rAt.y, yBefore - 40);
    XClassDelete((XClass*)pte);
}

XQ_TEST(XPlainTextEdit, anchorAtViewportOffsetAndExactHit)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XScrollBar* vsb;
    XTextControl* ctl;
    XString* href;
    XRect r;
    XPoint pt;
    char* plain;
    const char* found;
    int anchorStart;
    int line = 0;
    int col = 0;
    int contentX;
    int contentY;
    int scrollY;
    XQ_REQUIRE(pte != NULL);

    XWidget_setGeometry((XWidget*)pte, 0, 0, 320, 200);
    XPlainTextEdit_setPlainText(pte, "l0\nl1\nl2\nl3\nl4\nl5");
    XPlainTextEdit_appendHtml(pte, "<a href=\"http://example.com\">link</a>");
    ctl = pte->m_control;
    XQ_REQUIRE(ctl != NULL);
    XTextControl_setTextCursor(ctl, 0, 0, false); /* 无选区，排除选区路径。 */

    /* 动态定位锚点起点（appendHtml 在新段首插换行：[anchorStart, +4)）。 */
    plain = XTextControl_toPlainText(ctl);
    XQ_REQUIRE(plain != NULL);
    found = strstr(plain, "link");
    XQ_REQUIRE(found != NULL);
    anchorStart = (int)(found - plain);
    XFree_System(plain);
    XQ_CHECK_MSG(anchorStart > 0, "锚点须在首行之后才能检验滚动平移（start=%d）",
                 anchorStart);
    XTextControl_posToVisualLineCol(ctl, anchorStart, &line, &col);
    /* 用带位置 API 取视口矩形（含行左留白 2px、当前滚动 0）。 */
    r = XPlainTextEdit_cursorRectAt(pte, line, col);
    XQ_REQUIRE(r.height > 0);
    contentX = r.x - 2; /* XPE_TEXT_LEFT。 */
    contentY = r.y;

    /* ① 常规命中：视口点 = 内容点 + 2 ⇒ 返回 href。 */
    pt.x = contentX + 1 + 2;
    pt.y = contentY + r.height / 2;
    href = XPlainTextEdit_anchorAt(pte, &pt);
    XQ_REQUIRE(href != NULL);
    XQ_EQ_STR(XString_toUtf8(href), "http://example.com");
    XClassDelete((XClass*)href);

    /* ② ExactHit：视口 x=0 -> 内容 x=-2（文本左侧）⇒ Qt 返回空串；
       旧 FuzzyHit 会钳位到锚点起点返回 href，这条断言杀死旧行为。 */
    pt.x = 0;
    href = XPlainTextEdit_anchorAt(pte, &pt);
    XQ_REQUIRE(href != NULL);
    XQ_CHECK_MSG(XString_toUtf8(href) == NULL || XString_toUtf8(href)[0] == '\0',
                 "文本左侧点击应返回空串（ExactHit 未命中不钳位）");
    XClassDelete((XClass*)href);
    /* 同一视口点经旧（FuzzyHit）控制器入口仍命中 ⇒ 差异确实由精度口产生。 */
    href = XTextControl_anchorAt(ctl, &pt);
    XQ_REQUIRE(href != NULL);
    XQ_EQ_STR(XString_toUtf8(href), "http://example.com");
    XClassDelete((XClass*)href);

    /* ③ 视口→内容平移：滚动到锚点行，传入的视口 y 落在首行；
       不平移会命中首行（无锚点）返回空串，平移后命中锚点返回 href。 */
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)pte);
    XQ_REQUIRE(vsb != NULL);
    XScrollBar_setRange(vsb, 0, 10000);
    scrollY = contentY;
    XScrollBar_setValue(vsb, scrollY);
    pt.x = contentX + 1 + 2;
    pt.y = contentY + r.height / 2 - scrollY;
    href = XPlainTextEdit_anchorAt(pte, &pt);
    XQ_REQUIRE(href != NULL);
    XQ_EQ_STR(XString_toUtf8(href), "http://example.com");
    XClassDelete((XClass*)href);
    /* 原始视口点直接给控制器（不平移）应落空，证明平移是必要一环。 */
    href = XTextControl_anchorAtExact(ctl, &pt);
    XQ_REQUIRE(href != NULL);
    XQ_CHECK_MSG(XString_toUtf8(href) == NULL || XString_toUtf8(href)[0] == '\0',
                 "未做视口平移的直接控制查询应落空");
    XClassDelete((XClass*)href);

    href = XPlainTextEdit_anchorAt(pte, NULL);
    XQ_REQUIRE(href != NULL);
    XQ_CHECK(XString_toUtf8(href) == NULL || XString_toUtf8(href)[0] == '\0');
    XClassDelete((XClass*)href);
    XClassDelete((XClass*)pte);
}

#if XMENU_ON
/** @brief 按文案子串定位菜单动作（XString_toUtf8 空串返回 NULL）。 */
static XAction* xq_pteMenuAction(const XMenu* menu, const char* needle)
{
    const XVector* v;
    size_t i;
    size_t n;
    if (!menu) return NULL;
    v = XMenu_actions(menu);
    n = v ? XVector_size_base((const XContainer*)v) : 0;
    for (i = 0; i < n; ++i) {
        XAction* a = *(XAction**)XVector_at_base(v, (int64_t)i);
        const XString* s = a ? XAction_text_const(a) : NULL;
        const char* t = s ? XString_toUtf8(s) : NULL;
        if (t && strstr(t, needle)) return a;
    }
    return NULL;
}

XQ_TEST(XPlainTextEdit, standardContextMenuAtUsesClickPosition)
{
    XPlainTextEdit* pte = XPlainTextEdit_create(NULL, 0);
    XMenu* menu;
    XAction* copy;
    XRect r;
    XPoint pt;
    XQ_REQUIRE(pte != NULL);

    XPlainTextEdit_setPlainText(pte, "alpha\nbeta\ngamma");
    /* 选区 [6,10) = "beta"（控制器签名 (position, anchor, ...)）。 */
    XTextControl_setTextCursor(pte->m_control, 10, 6, false);

    /* 无参版：全局有选区 ⇒ 复制可用（旧路径保持不变）。 */
    menu = XPlainTextEdit_createStandardContextMenu(pte);
    XQ_REQUIRE(menu != NULL);
    copy = xq_pteMenuAction(menu, "复制");
    XQ_REQUIRE(copy != NULL);
    XQ_CHECK(XAction_isEnabled(copy));
    XClassDelete((XClass*)menu);

    /* 带位置：点在选区内（(1,3) -> 绝对 9）⇒ 复制可用。 */
    r = XPlainTextEdit_cursorRectAt(pte, 1, 3);
    pt.x = r.x + 1; /* 视口 x = 内容 x + 2；+1 落入该字形。 */
    pt.y = r.y + r.height / 2;
    menu = XPlainTextEdit_createStandardContextMenu_2(pte, &pt);
    XQ_REQUIRE(menu != NULL);
    copy = xq_pteMenuAction(menu, "复制");
    XQ_REQUIRE(copy != NULL);
    XQ_CHECK_MSG(XAction_isEnabled(copy), "选区内右键 -> 复制应可用");
    XClassDelete((XClass*)menu);

    /* 带位置：点在选区外（(0,2) -> 绝对 2）⇒ 复制灰化。
       这条杀死「忽略位置直接转发无参版」的旧行为（那时仍启用）。 */
    r = XPlainTextEdit_cursorRectAt(pte, 0, 2);
    pt.x = r.x + 1;
    pt.y = r.y + r.height / 2;
    menu = XPlainTextEdit_createStandardContextMenu_2(pte, &pt);
    XQ_REQUIRE(menu != NULL);
    copy = xq_pteMenuAction(menu, "复制");
    XQ_REQUIRE(copy != NULL);
    XQ_CHECK_MSG(!XAction_isEnabled(copy), "选区外右键 -> 复制应灰化");
    XClassDelete((XClass*)menu);

    /* NULL 位置退回无参版语义（仍有选区 ⇒ 可用）。 */
    menu = XPlainTextEdit_createStandardContextMenu_2(pte, NULL);
    XQ_REQUIRE(menu != NULL);
    copy = xq_pteMenuAction(menu, "复制");
    XQ_REQUIRE(copy != NULL);
    XQ_CHECK(XAction_isEnabled(copy));
    XClassDelete((XClass*)menu);

    XQ_CHECK(XPlainTextEdit_createStandardContextMenu_2(NULL, &pt) == NULL);
    XClassDelete((XClass*)pte);
}
#endif /* XMENU_ON */

#endif /* XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON */
