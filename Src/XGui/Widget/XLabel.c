/******************************************************************************
 * @file       XLabel.c
 * @brief      XLabel 标签控件实现（对标 Qt 6.8 QLabel 全部公开 API 的 C 适配）。
 * @details    实现要点：
 *             - 继承 XFrame（QLabel : QFrame）；生命周期走 XClass 体系：
 *               XLabel_init/create_ex 挂 XLabel 虚表，重载 Event /
 *               PaintEvent / ChangeEvent / Mouse* / Focus* / Copy / Move /
 *               Deinit；
 *             - 文本：m_text 保存原始文本，setText/setNum 写入；按
 *               textFormat 解释（AutoText 自动检测 HTML）生成显示文本
 *               m_displayText 与链接表 m_links（富文本最小子集：剥标签/
 *               标记、5 种 HTML 实体、<a href> 与 [label](url) 链接、
 *               <br>/<p> 与 Markdown 段落换行）；
 *             - 尺寸：sizeHint / minimumSizeHint / heightForWidth 全部按
 *               Qt 6.8 QLabelPrivate::sizeForWidth 语义实现（文本 =
 *               (文本宽高 + 2*margin ± indent) + 边框 contentsMargins；
 *               wordWrap 时高度随宽度变化，含 golden-ratio 收缩启发式）；
 *             - 绘制：drawContents 先画 XFrame 边框，再在客户区（减
 *               margin/indent）内绘制文本/像素图/绘图记录/影片；文本经
 *               内置 8x16 点阵字体（XPainter 文本原语逐字形输出），
 *               支持选中段高亮着色、链接着色/下划线与伙伴助记字符下划线；
 *             - 伙伴助记符：setBuddy 后显示文本按 qlabel.cpp 的
 *               ensureTextPopulated 口径去掉单个 '&'（"&&" 折叠为字面
 *               '&'），助记字符画下划线并经 XShortcut 全局表登记任意
 *               可打印字符（字母按平台归一为大写键码，含 CJK 码位）；
 *               激活时焦点转交伙伴（抽象按钮改 animateClick）；
 *             - 交互：LinksAccessibleByMouse 下悬停发 linkHovered、
 *               按下再释放于同一链接发 linkActivated；openExternalLinks
 *               置真时交平台服务外开（XPlatformServices_openUrlOnce）并
 *               **不再发 linkActivated**（对标 Qt qwidgettextcontrol.cpp:
 *               2956-2962：openUrl 的返回值被忽略，外开失败同样不发）；
 *               无平台集成（XPLATFORMINTEGRATION_ON == 0，⇔ Qt 的
 *               QT_NO_DESKTOPSERVICES）时恒发 linkActivated；
 *             - 选择：setSelection 为程序化子集（UTF-16 码元偏移），并
 *               支持鼠标拖选、左键双击选词及方向键/Home/End/Ctrl+A
 *               键盘选择；选区状态机自 2026-09-19 审计对齐迁移起由
 *               内持 XTextControl 控制器承载（对标 Qt QLabel 内持
 *               QWidgetTextControl）：壳只做布局反查（px→UTF-16）、
 *               UTF-16↔UTF-8 字节换算与焦点/事件编排，选区读写经
 *               XTextControl_setTextCursor/textCursor；悬停链接去重与
 *               linkHovered 发射迁控制器（壳经信号转发），键盘链接
 *               导航（Tab/回车）与选中复制（Ctrl+C）为增量能力；
 *             - 复用：几何/尺寸策略/焦点/光标/调色板/事件分发等全部走
 *               XWidget / XFrame 公共 API 与虚槽；容器、字符串、像素图、
 *               绘图记录、影片、信号机制均复用库内既有实现，不重复
 *               造轮子（对齐项目风格文档「优先复用库内已有实现」）。
 *             本模块不依赖任何平台 API，嵌入式可用；绘制全部走 XPainter。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include "XLabel.h"
#include "XStringUtils.h"
#include "XTextUtf8.h"
#include "XTextControl.h"
#include "XShortcut.h"
#include "XPlatformServices.h" /* 外链打开（openExternalLinks 路径） */
#if XABSTRACTBUTTON_ON
#include "XAbstractButton.h"
#include "XAbstractButton_Protected.h" /* XAbstractButton_isInstance/animateClick */
#endif /* XABSTRACTBUTTON_ON */

#include "XAlgorithm.h"
#include "XWidget_Protected.h"
#include "XFont.h"
#include "XMemory.h"
#include "XEventType.h"
#include "XEvent.h"
#include "XVarList.h"
#include "XPicture.h"
#if XMOVIE_ON
#include "XMovie.h"
#endif /* XMOVIE_ON */
#include "XCursor.h"
#include "XFont8x16.h"
#if XMENU_ON
#include "XMenu.h"
#endif /* XMENU_ON */

#if XWIDGET_ON && XFRAME_ON && XLABEL_ON

/** @brief 通过 XFontFace 读取当前字体的点阵度量。 */
static bool label_faceBitmapInfo(const XFont* font, XFontBitmapInfo* info)
{
    const XFontFace* face;
    XFontFaceInfo faceInfo;
    if (!info)
        return false;
    face = XFont_face(font);
    XMemset(&faceInfo, 0, sizeof(faceInfo));
    if (!face || !XFontFace_info_base(face, font, &faceInfo) ||
        faceInfo.m_kind != XFontFace_Bitmap)
        return false;
    *info = faceInfo.m_bitmap;
    return true;
}

/* ==================== 内部类型与工具 ==================== */

/**
 * @brief 富文本图片占位符字符（U+FFFC OBJECT REPLACEMENT CHARACTER）。
 * @details 对标 Qt QTextDocument 的对象占位字符用法（图片等对象在文档
 *          文本流里以 U+FFFC 占位，排版时按对象尺寸占位）。本框架的
 *          XLabel 富文本子集据此把 `<img src>` 落成一个占位字符，行内
 *          宽度由图片实际显示尺寸替换（见 label_measureRange）。
 */
#define LABEL_IMG_PLACEHOLDER 0xFFFC

/** @brief 一行文本的布局记录（UTF-8 字节区间 + 像素宽度）。 */
typedef struct LabelLine
{
    int m_start;   /**< 起始字节偏移（含）。 */
    int m_end;     /**< 结束字节偏移（排他）。 */
    int m_width;   /**< 本行像素宽度。 */
} LabelLine;

/** @brief 文本块布局结果（行数组 + 对齐后的绘制矩形）。 */
typedef struct LabelLayout
{
    LabelLine* m_lines;   /**< 行数组（调用方负责释放）。 */
    int m_lineCount;      /**< 行数。 */
    XRect m_rect;         /**< 绘制矩形（含垂直对齐偏移）。 */
} LabelLayout;

/* ==================== 内部函数声明 ==================== */

static void label_updateLabel(XLabel* self);
static void label_updateMouseTracking(XLabel* self);
static XSize label_sizeForWidth(const XLabel* self, int w);
static void label_freeLinks(XLabel* self);
static void label_freeImageRuns(XLabel* self);
static void label_addImageRun(XLabel* self, int offset, XString* url);
static const XLabelImageRun* label_imageRunAt(const XLabel* self, int offset);
static void label_resolveImages(XLabel* self);
#if XTEXTDOCUMENT_ON
static void label_forwardResourceProvider(XLabel* self);
#endif
static void label_rebuildDisplay(XLabel* self);
static int label_hitLinkAt(const XLabel* self, const XPoint* pos);
static int label_posToUtf16(const XLabel* self, const XPoint* pos);
static void label_selectWordAt(XLabel* self, int pos);
static void label_syncTextControl(XLabel* self);
static void label_ensureTextControlSync(const XLabel* self);
static int label_utf16ToByte(const XLabel* self, int pos);
static int label_byteToUtf16(const XLabel* self, int byte);
static void label_ctlCursor(const XLabel* self, int* position, int* anchor);
static bool label_hasSelection(const XLabel* self);
static void label_setCursorSelection(XLabel* self, int positionByte,
                                     int anchorByte);
static void label_extendSelectionTo(XLabel* self, int pos);
static void label_collapseSelection(XLabel* self);
static void label_ctlSelectionUtf16(const XLabel* self, int* start, int* end);
static bool label_byteToControlPoint(const XLabel* self, int byte,
                                     XPoint* out);

/** @brief 伙伴控件 destroyed 自摘槽（定义在「伙伴与链接」节；
 *         VXLabel_deinit/copy/move 与 setBuddy 共用）。 */
static void label_buddyDestroyedSlot(XObject* receiver, XVarList* args);

/** @brief 解码 UTF-8 码点（定义在「断行机会」节；助记键提取共用）。 */
static int label_utf8Codepoint(const char* s, int remain, uint32_t* out);

/** @brief 伙伴助记符快捷键激活槽（对标 QLabel::event(QEvent::Shortcut)）。 */
static void label_buddyShortcutSlot(XObject* receiver, XVarList* args);
/** @brief 释放伙伴助记符快捷键绑定。 */
static void label_detachBuddyShortcut(XLabel* self);
/** @brief 按当前显示文本/伙伴重建助记符快捷键绑定。 */
static void label_syncBuddyShortcut(XLabel* self);
/** @brief 按 Qt 助记符口径改写显示文本（删除单个 '&'、记录助记字符）。 */
static void label_applyMnemonic(XLabel* self);

/** @brief 按控件布局方向转换逻辑水平对齐（对标 QStyle::visualAlignment）。 */
static XAlignments label_visualAlignment(const XLabel* self,
                                         XAlignments alignment)
{
    XWidgetLayoutDirection direction;
    if (!(alignment & XAlignment_HorizontalMask))
        alignment |= XAlignment_Left;
    if (alignment & XAlignment_Absolute)
        return alignment;
    if (!(alignment & (XAlignment_Left | XAlignment_Right)))
        return alignment;
    direction = XWidget_layoutDirection((const XWidget*)self);
    if (direction == XWidgetLayoutDirection_RightToLeft)
        alignment ^= (XAlignment_Left | XAlignment_Right);
    alignment |= XAlignment_Absolute;
    return alignment;
}

/* ==================== UTF-8 / UTF-16 长度小工具（复用 XTextUtf8/XChar 语义） ==================== */

/** @brief 返回 s 处 UTF-8 码点的字节长度（1~4；无效序列按 1）。
 *  @details 解码统一委托共享文本工具层 XTextUtf8_seqLen（与 XLineEdit/
 *           XPlainTextEdit 的边界扫描同一口径），本函数仅保留 XLabel 既有
 *           调用约定：s 为空、s[0] 为 NUL 或 remain<1 时返回 0，供逐字形
 *           扫描循环以“长度<=0”作为终止条件（原行为不变）。remain 为自 s
 *           起的剩余字节数，用于按共享层契约钳制序列不越界。 */
static int label_utf8len(const char* s, int remain)
{
    if (!s || remain < 1 || s[0] == '\0') return 0;
    return XTextUtf8_seqLen(s, remain);
}

/** @brief 返回 UTF-8 首字节对应码点在 UTF-16 中的码元数（1 或 2）。 */
static int label_utf16len(const char* utf8)
{
    unsigned char c;
    if (!utf8 || utf8[0] == '\0') return 0;
    c = (unsigned char)utf8[0];
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 1;
    if ((c & 0xF0) == 0xE0) return 1;
    if ((c & 0xF8) == 0xF0) return 2;
    return 1;
}

/** @brief 计算 [start,end) 字节区间在 UTF-16 中的码元数。 */
static int label_utf16lenRange(const char* utf8, int start, int end)
{
    int p = start;
    int n = 0;
    while (p < end) {
        int l = label_utf8len(&utf8[p], end - p);
        if (l <= 0) break;
        n += label_utf16len(&utf8[p]);
        p += l;
    }
    return n;
}

/** @brief 当前显示文本的 UTF-8 字节长度（供链接字节偏移定位）。 */
static int label_displayByteLen(const XString* display)
{
    return display ? (int)XString_toUtf8_length(display) : 0;
}

/* ==================== 控制器适配层（XTextControl 宿主） ==================== */
/* 选区状态机自 2026-09-19 审计对齐迁移起由内持 XTextControl 承载：
   控制器以文档绝对 UTF-8 字节偏移承载光标/锚点对，公开 API 仍维持
   UTF-16 码元契约，换算收口在本适配层（对标 Qt 壳做 contentsOffset
   平移、控制器持光标的分工）。 */

/** @brief 控制器文档字节长度（各行长 + 行间 '\n' 各 1 字节）。 */
static int label_controlDocLen(const XTextControl* ctl)
{
    int i;
    int len = 0;
    if (!ctl) return 0;
    for (i = 0; i < ctl->m_lineCount; ++i)
        len += ctl->m_lines[i].len;
    if (ctl->m_lineCount > 1)
        len += ctl->m_lineCount - 1;
    return len;
}

/** @brief 把 UTF-16 码元偏移换算为显示文本 UTF-8 字节偏移（越界钳位）。 */
static int label_utf16ToByte(const XLabel* self, int pos)
{
    const char* utf8;
    int total;
    int p = 0;
    int u16 = 0;
    if (!self || !self->m_displayText) return 0;
    label_ensureTextControlSync(self);
    utf8 = XString_toUtf8(self->m_displayText);
    total = label_displayByteLen(self->m_displayText);
    if (!utf8 || pos < 0) return 0;
    while (p < total && u16 < pos) {
        int l = label_utf8len(utf8 + p, total - p);
        if (l <= 0) break;
        u16 += label_utf16len(utf8 + p);
        p += l;
    }
    return p;
}

/** @brief 把显示文本 UTF-8 字节偏移换算为 UTF-16 码元偏移（越界钳位）。 */
static int label_byteToUtf16(const XLabel* self, int byte)
{
    const char* utf8;
    int total;
    int p = 0;
    int u16 = 0;
    if (!self || !self->m_displayText) return 0;
    label_ensureTextControlSync(self);
    utf8 = XString_toUtf8(self->m_displayText);
    total = label_displayByteLen(self->m_displayText);
    if (!utf8 || byte < 0) return 0;
    if (byte > total) byte = total;
    while (p < byte) {
        int l = label_utf8len(utf8 + p, total - p);
        if (l <= 0 || p + l > byte) break;
        u16 += label_utf16len(utf8 + p);
        p += l;
    }
    return u16;
}

/** @brief 读取控制器光标（position/anchor，文档绝对字节偏移）。 */
static void label_ctlCursor(const XLabel* self, int* position, int* anchor)
{
    XTextControl_textCursor(self ? self->m_textControl : NULL,
                            position, anchor);
}

/** @brief 查询控制器是否持有选区（position != anchor）。 */
static bool label_hasSelection(const XLabel* self)
{
    int pos = 0;
    int anchor = 0;
    if (!self || !self->m_textControl) return false;
    label_ctlCursor(self, &pos, &anchor);
    return pos != anchor;
}

/** @brief 写控制器光标（position/anchor 为显示文本字节偏移，控制器钳位）。 */
static void label_setCursorSelection(XLabel* self, int positionByte,
                                     int anchorByte)
{
    if (!self || !self->m_textControl) return;
    XTextControl_setTextCursor(self->m_textControl, positionByte,
                               anchorByte, false);
}

/** @brief KeepAnchor 语义扩展选区到 UTF-16 位置 pos（锚点保持不动）。 */
static void label_extendSelectionTo(XLabel* self, int pos)
{
    int anchor = 0;
    int byte;
    if (!self || !self->m_textControl) return;
    label_ctlCursor(self, NULL, &anchor);
    byte = label_utf16ToByte(self, pos);
    label_setCursorSelection(self, byte, anchor);
}

/** @brief 塌陷选区（锚点并回光标，对标 clearSelection）。 */
static void label_collapseSelection(XLabel* self)
{
    int pos = 0;
    int anchor = 0;
    if (!self || !self->m_textControl) return;
    label_ctlCursor(self, &pos, &anchor);
    (void)anchor;
    label_setCursorSelection(self, pos, pos);
}

/**
 * @brief      读控制器选区并换算为 UTF-16 区间 [start,end)。
 * @details    无选区时 start/end 均为 -1（保持“selectionStart 返回 -1”
 *             哨兵语义）；end 为排他 UTF-16 码元偏移。
 */
static void label_ctlSelectionUtf16(const XLabel* self, int* start, int* end)
{
    int pos = 0;
    int anchor = 0;
    int s, e;
    if (start) *start = -1;
    if (end) *end = -1;
    if (!self || !self->m_textControl || !self->m_displayText) return;
    label_ctlCursor(self, &pos, &anchor);
    if (pos == anchor) return;
    s = pos < anchor ? pos : anchor;
    e = pos < anchor ? anchor : pos;
    if (start) *start = label_byteToUtf16(self, s);
    if (end) *end = label_byteToUtf16(self, e);
}

/**
 * @brief      把显示文本字节偏移合成为控制器内容坐标点。
 * @details    控制器 hitTest 按自身平铺行模型（y/行高 + 逐码点宽累加）
 *             反查，与标签视觉布局（自动换行/对齐/缩进/字号缩放）不同
 *             空间；壳先经布局反查得到字节偏移，再按控制器行盒合成等
 *             价点（行 = 字节所在行，x = 行内前缀宽），保证控制器命中
 *             与标签布局反查逐字节一致（宽度用控制器自有字体，与
 *             hitTest 同源，天然自洽）。
 */
static bool label_byteToControlPoint(const XLabel* self, int byte,
                                     XPoint* out)
{
    const XTextControl* ctl;
    int acc = 0;
    int line = 0;
    int col;
    int x;
    XFont font;
    if (!self || !self->m_textControl || !out) return false;
    ctl = self->m_textControl;
    label_ensureTextControlSync(self);
    if (!ctl->m_lines || ctl->m_lineCount <= 0) return false;
    if (byte < 0) byte = 0;
    {
        int total = label_controlDocLen(ctl);
        if (byte > total) byte = total;
    }
    /* 行定位：行 i 起点 = Σ_{j<i}(行 j 长 + 1 字节 '\n')。 */
    {
        int i;
        for (i = 0; i < ctl->m_lineCount; ++i) {
            int len = ctl->m_lines[i].len;
            if (byte <= acc + len || i == ctl->m_lineCount - 1) {
                line = i;
                break;
            }
            acc += len + 1;
        }
    }
    col = byte - acc;
    if (col < 0) col = 0;
    if (col > ctl->m_lines[line].len) col = ctl->m_lines[line].len;
    XTextControl_font(ctl, &font);
    x = XPainter_textWidthRange(&font,
                                ctl->m_lines[line].data ?
                                    ctl->m_lines[line].data : "",
                                0, col);
    XClassDeinit((XClass*)&font); /* 显式转换：与本文件既有告警口径解耦 */
    if (x < 0) x = 0;
    out->x = x;
    out->y = line * (ctl->m_lineHeight > 0 ? ctl->m_lineHeight : 1);
    return true;
}

/** @brief 原样写入字节串（防御性钳位，保证 NUL 冗余位）。 */
static void label_htmlPutRaw(char* out, int cap, int* o,
                             const char* s, int n)
{
    if (n > 0 && *o + n < cap) {
        XMemcpy(out + *o, s, (size_t)n);
        *o += n;
    }
}

/** @brief HTML 文本转义写入：& < > " 四字符（控制器解析端可无损还原）。 */
static void label_htmlPutEscapedText(char* out, int cap, int* o,
                                     const char* utf8, int from, int to)
{
    int i = from;
    while (i < to && *o + 8 < cap) {
        unsigned char c = (unsigned char)utf8[i];
        if (c == '&') { XMemcpy(out + *o, "&amp;", 5); *o += 5; }
        else if (c == '<') { XMemcpy(out + *o, "&lt;", 4); *o += 4; }
        else if (c == '>') { XMemcpy(out + *o, "&gt;", 4); *o += 4; }
        else if (c == '"') { XMemcpy(out + *o, "&quot;", 6); *o += 6; }
        else { out[(*o)++] = (char)c; }
        ++i;
    }
}

/**
 * @brief      由显示文本与链接表合成控制器 HTML 子集装载串。
 * @details    文本经实体转义后可被控制器解析端逐字节还原（解析端仅对
 *             '&' 触发实体解码，而 '&' 已全部转义）；链接区间以
 *             <a href>...</a> 登记且闭合标签 </a> 显式写入，锚点字节
 *             区间与标签自有链接表一致。
 *             href 原样写入（控制器注册表中的 href 仅供键盘导航等内部
 *             路径消费；激活/悬停发射始终使用标签自有 href 保真）。
 * @return     堆缓冲（XMEMORY_TYPE_HYBRID，调用方释放）；失败返回 NULL。
 */
static char* label_buildControlHtml(const XLabel* self)
{
    const char* utf8;
    int total;
    int cap, o = 0, li, i;
    char* out;
    if (!self || !self->m_displayText) return NULL;
    utf8 = XString_toUtf8(self->m_displayText);
    total = label_displayByteLen(self->m_displayText);
    if (!utf8) return NULL;
    cap = total * 6 + 16;
    for (li = 0; li < self->m_linkCount; ++li) {
        cap += 48; /* <a href=""></a> 两侧标签余量 */
        if (self->m_links[li].m_href)
            cap += (int)XString_toUtf8_length(self->m_links[li].m_href) + 16;
    }
    out = (char*)XMemory_malloc((size_t)cap, XMEMORY_TYPE_HYBRID);
    if (!out) return NULL;
    i = 0;
    for (li = 0; li < self->m_linkCount; ++li) {
        int s = self->m_links[li].m_start;
        int e = self->m_links[li].m_end;
        if (s < i || e <= s || s > total) continue; /* 越界/乱序防御 */
        if (s > i)
            label_htmlPutEscapedText(out, cap, &o, utf8, i, s);
        label_htmlPutRaw(out, cap, &o, "<a href=\"", 9);
        if (self->m_links[li].m_href) {
            const char* h = XString_toUtf8(self->m_links[li].m_href);
            if (h)
                label_htmlPutRaw(out, cap, &o, h, (int)XStrlen(h));
        }
        label_htmlPutRaw(out, cap, &o, "\">", 2);
        label_htmlPutEscapedText(out, cap, &o, utf8, s, e);
        /* 闭链标签必须落盘：控制器解析端仅在 </a> 处回调登记锚点区间，
           缺失则控制器锚点注册表为空，悬停（linkHovered/手型光标）与
           键盘锚点导航全部失效（对标 Qt 链接区间闭合语义）。 */
        label_htmlPutRaw(out, cap, &o, "</a>", 4);
        i = e;
    }
    label_htmlPutEscapedText(out, cap, &o, utf8, i, total);
    out[o] = '\0';
    return out;
}

/**
 * @brief      把显示文本与链接表同步进控制器（文档镜像 + 锚点注册表）。
 * @details    以控制器 HTML 子集为载体整体重置（对标 Qt 把已生成的
 *             文档交给 control 承载）；同步前捕获控制器光标并在同步后
 *             按新文档长度钳位恢复，保持「setText 不清除既有选区」的
 *             现行语义（clearContents 路径先塌陷选区再同步）。
 */
static void label_syncTextControl(XLabel* self)
{
    XTextControl* ctl;
    int pos = 0;
    int anchor = 0;
    char* html;
    if (!self || !self->m_textControl) return;
    ctl = self->m_textControl;
    label_ctlCursor(self, &pos, &anchor);
    html = label_buildControlHtml(self);
    if (!html) return; /* 分配失败：控制器保留旧镜像，不中断显示 */
    XTextControl_setHtml(ctl, html);
    XMemory_free(html, XMEMORY_TYPE_HYBRID);
    {
        int total = label_controlDocLen(ctl);
        if (pos > total) pos = total;
        if (anchor > total) anchor = total;
        if (pos < 0) pos = 0;
        if (anchor < 0) anchor = 0;
        XTextControl_setTextCursor(ctl, pos, anchor, false);
    }
}

/**
 * @brief      把控制器里的编辑结果拉回壳的显示文本（TextEditable 路径）。
 * @details    Qt 的 QLabel 在 TextEditable 下编辑的是内部 QTextControl，
 *             绘制/选区都由 control 承载，而 `QLabel::text()` 仍返回
 *             setText 设过的原串（qlabel.cpp 的 setText/updateLabel 从不
 *             把编辑结果写回 text 属性）。本库的绘制取壳的
 *             m_displayText，故编辑事件之后必须把控制器纯文本拉进显示层：
 *             - 只更新 m_displayText（显示文本），**m_text 保持原串** ⇒
 *               `text()`/`selectedText()` 之类的属性口径与 Qt 同义；
 *             - 链接表清空（编辑后的纯文本不再有锚点，与「控制器文档被
 *               纯文本整体替换」同义）；
 *             - 助记符/伙伴快捷键不重建（Qt 同：编辑不改 text 属性、
 *               不重跑 '&' 解析）；
 *             - 刷新尺寸提示与重绘（显示文本变了，sizeHint 必须跟随）。
 * @note       只拉**已提交**文本：输入法 preedit 尚未落到控制器文档时
 *             不在显示层出现（与 Qt 一样以控制器绘制 preedit；本库壳层
 *             不画 preedit 是既有边界，至少不再像旧实现那样把 preedit
 *             状态整体重置掉）。
 */
static void label_pullEditedText(XLabel* self)
{
    char* plain;
    const char* current;
    if (!self || !self->m_textControl) return;
    plain = XTextControl_toPlainText(self->m_textControl);
    if (!plain) return;
    /* 同值早退：未改变文档的按键（方向键/未接受键）不触发重新布局与
       重绘（XString_toUtf8 对空串返回 NULL，按 "" 归一比较）。 */
    current = self->m_displayText ? XString_toUtf8(self->m_displayText) : NULL;
    if (!current) current = "";
    if (XStrcmp(current, plain) == 0) {
        XFree_System(plain);
        return;
    }
    if (!self->m_displayText) self->m_displayText = XString_create();
    if (self->m_displayText)
        XString_assign_utf8(self->m_displayText, plain);
    XFree_System(plain);
    label_freeLinks(self);
    self->m_isTextLabel = true;
    label_updateLabel(self);
    XWidget_update((XWidget*)self);
}

/**
 * @brief      控制器文档与显示文本不一致时重同步（自愈守卫）。
 * @details    两条方向相反的自愈路径：
 *             - **TextEditable**：控制器可能编辑自身文档导致镜像漂移 ⇒
 *               以**控制器为准**拉回壳的显示文本（控制器→壳，见
 *               label_pullEditedText；Qt 此时也是控制器持有内容）；
 *             - 其余交互模式：壳是内容所有者（控制器只承载选区/链接），
 *               漂移时以壳的显示文本整体重置控制器镜像（壳→控制器）。
 * @note       常规路径为一次整数比较，无可观测开销；罕见自愈路径需
 *             就地修复状态，故对 const 入参做收窄（**可观测**状态不变：
 *             显示文本本来就是 controller 内容的投影）。
 */
static void label_ensureTextControlSync(const XLabel* self)
{
    if (!self || !self->m_textControl || !self->m_displayText) return;
    if (label_controlDocLen(self->m_textControl) !=
        label_displayByteLen(self->m_displayText)) {
        if (self->m_textInteractionFlags &
            XLabelTextInteraction_TextEditable)
            label_pullEditedText((XLabel*)self);
        else
            label_syncTextControl((XLabel*)self);
    }
}


/* ==================== 点阵字号缩放小工具（复用 XWidget/XFont） ==================== */

/** @brief 从基类 XFont 读取像素字号；未设置（<=0）回退默认 16。 */
static int label_pixelSize(const XLabel* self)
{
    XFont f;
    XFontBitmapInfo info;
    int px;
    if (!self) return XFONT_DEFAULT_PIXEL_SIZE > 0
                       ? XFONT_DEFAULT_PIXEL_SIZE : XFONT8X16_HEIGHT;
    f = XWidget_font((XWidget*)self);
    XMemset(&info, 0, sizeof(info));
    info.m_height = XFONT8X16_HEIGHT;
    info.m_rowBytes = 1;
    (void)label_faceBitmapInfo(&f, &info);
    px = XFont_bitmapPixelSize(&f, info.m_height);
    XClassDeinit(&f);
    return px;
}

/** @brief 读取当前字体字库度量；不可用时回退内置 8x16 度量。 */
static XFontBitmapInfo label_bitmapInfo(const XLabel* self)
{
    XFontBitmapInfo info;
    XFont f;
    XMemset(&info, 0, sizeof(info));
    info.m_width = XFONT8X16_WIDTH;
    info.m_height = XFONT8X16_HEIGHT;
    info.m_ascent = XFONT8X16_ASCENT;
    info.m_descent = XFONT8X16_DESCENT;
    info.m_rowBytes = 1;
    info.m_bpp = 1;
    if (!self)
        return info;
    f = XWidget_font((XWidget*)self);
    (void)label_faceBitmapInfo(&f, &info);
    XClassDeinit(&f);
    return info;
}

/** @brief 返回按目标像素字号计算的实际缩放因子。 */
static float label_scale(const XLabel* self)
{
    XFont f;
    XFontBitmapInfo info;
    float sc;
    if (!self) return 1.0f;
    f = XWidget_font((XWidget*)self);
    XMemset(&info, 0, sizeof(info));
    info.m_height = XFONT8X16_HEIGHT;
    info.m_rowBytes = 1;
    info.m_bpp = 1;
    (void)label_faceBitmapInfo(&f, &info);
    sc = (float)(XFont_pixelSize(&f) > 0 ? XFont_pixelSize(&f) : info.m_height) /
         (float)(info.m_height > 0 ? info.m_height : 1);
    XClassDeinit(&f);
    return sc;
}

/** @brief 将字库度量按当前字体的最终像素高度换算为设备像素。 */
static int label_scaledMetric(const XLabel* self, int baseMetric)
{
    float value;
    if (baseMetric <= 0)
        return 0;
    value = (float)baseMetric * (float)label_scale(self);
    return value < 1.0f ? 1 : (int)(value + 0.5f);
}

static int label_scaledMetricValue(int baseMetric, float scale)
{
    float value;
    if (baseMetric <= 0 || !(scale > 0.0f))
        return 0;
    value = (float)baseMetric * scale;
    return value < 1.0f ? 1 : (int)(value + 0.5f);
}

/** @brief 缩放后单字宽（= 8 x scale）。 */
static int label_advance(const XLabel* self)
{
    return label_scaledMetric(self, label_bitmapInfo(self).m_width);
}

/** @brief 返回一个 UTF-8 字形按当前 LVGL 字库计算后的设备宽度。 */
static int label_glyphAdvance(const XFont* font, const char* utf8,
                              int glyphLen, int fallback)
{
    int width;
    if (!utf8 || glyphLen <= 0)
        return fallback > 0 ? fallback : 1;
    width = XPainter_textWidthRange(font, utf8, 0, glyphLen);
    return width > 0 ? width : (fallback > 0 ? fallback : 1);
}

/**
 * @brief 测量一段文本的像素宽度（行内图片按其显示宽度计入）。
 * @details 无图片运行时走 XPainter_textWidthRange 的整段快路径（与既有
 *          行为逐像素一致）；**有图片运行**时逐字形步进，占位符位置用
 *          图片显示宽替换字形宽——保证「行宽 = 绘制实际占宽」（绘制
 *          路径同口径），否则图片会与后续文字重叠。
 */
static int label_measureRange(const XLabel* self, const XFont* font,
                              const char* utf8, int start, int end)
{
    int p = start;
    int w = 0;
    int fallback;
    if (!self || self->m_imageRunCount <= 0)
        return XPainter_textWidthRange(font, utf8, start, end);
    fallback = label_advance(self);
    while (p < end) {
        int len = label_utf8len(&utf8[p], end - p);
        const XLabelImageRun* run;
        if (len <= 0) break;
        run = label_imageRunAt(self, p);
        if (run)
            w += run->m_width;
        else
            w += label_glyphAdvance(font, &utf8[p], len, fallback);
        p += len;
    }
    return w;
}

/** @brief 缩放后行高（= 16 x scale）。 */
static int label_lineHeight(const XLabel* self)
{
    return label_scaledMetric(self, label_bitmapInfo(self).m_height);
}

/** @brief 缩放后基线以上高度（= 13 x scale）。 */
static int label_ascent(const XLabel* self)
{
    return label_scaledMetric(self, label_bitmapInfo(self).m_ascent);
}

/** @brief 缩放后基线以下高度（= 3 x scale）。 */
/* [死码清理] label_descent 已删除：全仓无调用点（见审计清单）。
 */

/* ==================== 信号发射（复用 XObject 信号机制） ==================== */

/** @brief 链接信号参数释放回调：释放列表内拷贝的 XString。 */
static void label_linkSignal_del(XVarList* list)
{
    XVarList_args_1(list, XString*, link);
    if (link)
        XClassDelete((XClass*)link);
}

/** @brief 发射携带 XString* 的链接信号；无接收者时释放参数列表。 */
static void label_emitLinkSignal(XLabel* self, size_t signal,
                                 const XString* link)
{
    XString* copy;
    XVarList* args;
    copy = link ? XString_create_copy(link) : XString_create();
    if (!copy) return;
    args = XVarList_Create(XVar(XString*, copy));
    if (!args) {
        XClassDelete((XClass*)copy);
        return;
    }
    if (self && ((XObject*)self)->m_signalSlot)
        XObject_emitSignal((XObject*)self, signal, args,
                           label_linkSignal_del, NULL, XEVENT_PRIORITY_NORMAL);
    else {
        XVarList_setArgsDel(args, label_linkSignal_del);
        XVarList_delete(args);
    }
}

/** @brief 发射空字符串 linkHovered（表示离开所有链接）。 */
static void label_emitHoverLeave(XLabel* self)
{
    XString* empty;
    if (!self) return;
    empty = XString_create();
    if (!empty) return;
    label_emitLinkSignal(self, (size_t)XLabel_linkHovered_signal, empty);
    XClassDelete((XClass*)empty);
}

/**
 * @brief      链接激活统一出口（外链开关 + 无平台集成回落）。
 * @details    对标 Qt QWidgetTextControlPrivate::activateLinkUnderCursor
 *             （qwidgettextcontrol.cpp:2956-2962）：
 *             ```cpp
 *             #ifndef QT_NO_DESKTOPSERVICES
 *                 if (openExternalLinks)
 *                     QDesktopServices::openUrl(href);   // 返回值被忽略
 *                 else
 *             #endif
 *                     emit linkActivated(href);
 *             ```
 *             即 openExternalLinks 为真时**只调外开、无论成功与否都不发
 *             linkActivated**（Qt 不看 openUrl 的 bool 结果）；为假才发信号。
 *             编译期没有桌面服务（Qt 的 QT_NO_DESKTOPSERVICES ⇔ 本框架的
 *             XPLATFORMINTEGRATION_ON == 0）时整段外开被裁掉 ⇒ 恒发信号。
 *             X 旧实现把「外开被拒」也兜底成 linkActivated，与外链开关的
 *             文档契约（"instead of emitting the linkActivated() signal"，
 *             qlabel.cpp:619-633）相反，已按 Qt 原文订正。
 * @note       壳的两条激活路径（鼠标释放命中链接、键盘回车命中选区）都
 *             经本函数，XLabel 的可观察行为以本函数为准。内持
 *             XTextControl 的同名开关只作标志同步；其
 *             xtc_activateLinkUnderCursor 仍保留「外开失败兜底发信号」的
 *             旧口径（该控制器不在 QLabel 对齐范围，登记为遗留）。
 */
static void label_activateLink(XLabel* label, const XString* href)
{
    if (!label || !href) return;
#if XPLATFORMINTEGRATION_ON
    if (label->m_openExternalLinks) {
        /* Qt 6.8：openUrl 的返回值被忽略——外开失败也不发 linkActivated
         * （不把外链误当内链派发给应用）。 */
        XPlatformServices_openUrlOnce(XString_toUtf8(href));
        return;
    }
#else
    /* 无平台集成（⇔ QT_NO_DESKTOPSERVICES）：外开整段裁掉，落下去发信号。 */
#endif /* XPLATFORMINTEGRATION_ON */
    label_emitLinkSignal(label, (size_t)XLabel_linkActivated_signal, href);
}

/**
 * @brief      控制器 linkHovered → 壳信号/手型光标转发槽。
 * @details    悬停链接状态与去重发射归控制器（按 href 字符串去重）；
 *             壳在此把控制器串转发为公开 linkHovered 信号并维护手型
 *             光标（悬停进入/离开发射的迁入承接点，对标 Qt QLabel 把
 *             控制器 linkHovered 转接为自身信号）。
 */
static void label_linkHoveredForward(XObject* receiver, XVarList* args)
{
    XLabel* label = (XLabel*)receiver;
    if (!label || !args) return;
    /* 控制器以 char*（堆拷贝随参数表释放）发射；此处只读。 */
    XVarList_args_1(args, char*, link);
    if (link && link[0]) {
        XString* s = XString_create_utf8(link);
        XCursor cursor;
        if (s) {
            XLabel_linkHovered_signal(label, s);
            XClassDelete((XClass*)s);
        }
        XCursor_init(&cursor);
        XCursor_setShape(&cursor, XCursor_PointingHand);
        XWidget_setCursor((XWidget*)label, &cursor);
    } else {
        label_emitHoverLeave(label);
        XWidget_unsetCursor((XWidget*)label);
    }
}

/** @brief 控制器 linkHovered 信号标识（NULL 发射体取标识，不触发发射）。 */
#define LABEL_LINKHOVERED_SIGNAL_ID \
    ((size_t)XTextControl_linkHovered_signal(NULL, ""))

/** @brief 建立控制器 → 壳的信号转发连接（宿主接线，copy/move 后重接）。 */
static void label_connectTextControl(XLabel* self)
{
    if (!self || !self->m_textControl) return;
    XObject_connect((XObject*)self->m_textControl,
                      LABEL_LINKHOVERED_SIGNAL_ID,
                      (XObject*)self, label_linkHoveredForward,
                      XConnectionType_Direct);
}

/**
 * @brief      控制器字体去堆家族（规避 XTextControl_size 的已知缺陷）。
 * @details    缺口登记（XTextControl.c:3499-3506，本次不得改动控制器）：
 *             XTextControl_size 以 XMemcpy 浅拷贝 m_font 后调用
 *             XClassDeinit，VXFont_deinit 会 delete 控制器自有
 *             m_family（堆 XString），致使控制器 m_font.family 悬垂，
 *             随后的 ensureCursorVisible→cursorRectAt 读族名即崩溃
 *             （setPlainText/setHtml/clear 内部必经，见回归测试
 *             test_label_contract 首个 setText）。本控件经公开 API
 *             XTextControl_setFont 下发「family 为空」的默认度量字体：
 *             家族为 NULL 后缺陷路径退化为空操作，且 XFont_face 对空
 *             家族回退 XFONT_DEFAULT_FAMILY，字库解析与度量完全一致
 *             （控制器几何仅用于壳字节↔控制器坐标的往返换算，两侧同
 *             源，自洽不变）。控制器缺陷修复（size() 改深拷贝或删除
 *             该处 deinit）后本函数可整体移除。
 */
static void label_detachControlFont(XTextControl* ctl)
{
    XFont font;
    if (!ctl) return;
    XFont_init(&font);
    XFont_setFamily(&font, NULL); /* 空家族：face 解析回退默认字库；
                                     setFamily 已释放堆 family，栈对象
                                     无需再析构（家族为 NULL 无副作用） */
    XTextControl_setFont(ctl, &font);
}

/* ==================== 调色板前景角色（复用 XWidget 角色规则） ==================== */

/** @brief 返回绘制文本用的前景角色（对标 QWidget::foregroundRole 推断规则）。 */
static XPaletteColorRole label_foregroundRole(const XLabel* self)
{
    XPaletteColorRole role = XWidget_foregroundRole((XWidget*)self);
    if (role != XPaletteColorRole_NoRole)
        return role;
    switch (XWidget_backgroundRole((XWidget*)self)) {
    case XPaletteColorRole_Button:
        return XPaletteColorRole_ButtonText;
    case XPaletteColorRole_Base:
        return XPaletteColorRole_Text;
    case XPaletteColorRole_Dark:
    case XPaletteColorRole_Shadow:
        return XPaletteColorRole_Light;
    case XPaletteColorRole_Highlight:
        return XPaletteColorRole_HighlightedText;
    case XPaletteColorRole_ToolTipBase:
        return XPaletteColorRole_ToolTipText;
    default:
        return XPaletteColorRole_WindowText;
    }
}

/** @brief 取指定角色颜色为 ARGB32；无调色板能力时回退纯黑。 */
static uint32_t label_color(const XLabel* self, XPaletteColorRole role)
{
#if XPALETTE_ON
    XPalette palette = XWidget_palette((XWidget*)self);
    XColor c = XPalette_color(&palette, XPaletteColorGroup_Current, role);
    return XColor_rgba(&c);
#else
    (void)self;
    (void)role;
    return 0xFF000000u;
#endif /* XPALETTE_ON */
}

/* ==================== 富文本 / Markdown 最小子集解析 ==================== */

/** @brief 判断文本是否“像 HTML”（对标 Qt 6.8.3 mightBeRichTextImpl）。 */
static bool label_mightBeRichText(const char* utf8)
{
    const char* lt;
    char name0;
    if (!utf8 || !*utf8) return false;
    lt = XStrchr(utf8, '<');
    if (!lt) return false;
    name0 = lt[1];
    /* [对齐 Qt 6.8.3 qtextdocument.cpp mightBeRichTextImpl] '<' 后必须
     * 紧跟标签名首字母（'/'+字母为闭标签）且段内有 '>' 才判富文本——
     * 此前任意非 &/< 字符即放行，比较符文本（"i <3 u>"、"a<-b"）被
     * 误判为 HTML 剥掉伪标签（渲染维度审计 F5）。Qt 侧还查已知元素
     * 表（lookupElement），本框架解析器接受任意标签名，故放宽为
     * 『字母开头的标签名』即两侧语义最贴近点。 */
    if (name0 == '/') name0 = lt[2];
    if (!((name0 >= 'A' && name0 <= 'Z') || (name0 >= 'a' && name0 <= 'z')))
        return false;
    return XStrchr(lt, '>') != NULL;
}

/** @brief 标签首词是否等于 name（大小写不敏感，遇空格/斜杠/大于号结束）。 */
static bool label_tagIs(const char* tag, const char* name)
{
    int i = 0;
    while (tag[i] && tag[i] != ' ' && tag[i] != '/' && tag[i] != '>') {
        char c = tag[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (name[i] == '\0' || c != name[i]) return false;
        ++i;
    }
    return name[i] == '\0' &&
           (tag[i] == '\0' || tag[i] == ' ' || tag[i] == '/' || tag[i] == '>');
}

/** @brief 判断标签是否为 name 的闭合标签（< /name ...>）。 */
static bool label_tagIsClose(const char* tag, const char* name)
{
    return tag && tag[0] == '/' && label_tagIs(tag + 1, name);
}

/** @brief 从 <a ...> 标签文本中提取 href 属性值；无则返回 NULL。 */
static XString* label_extractHref(const char* tag)
{
    const char* h = XStrstr(tag, "href");
    const char* end;
    char quote;
    if (!h) return NULL;
    h += 4;
    while (*h == ' ' || *h == '\t') ++h;
    if (*h != '=') return NULL;
    ++h;
    while (*h == ' ' || *h == '\t') ++h;
    quote = *h;
    if (quote != '"' && quote != '\'') return NULL;
    ++h;
    end = XStrchr(h, quote);
    if (!end) return NULL;
    return XString_create_with_length_utf8(h, (size_t)(end - h));
}

/**
 * @brief 从 <img ...> 标签文本中提取 src 属性值；无则返回 NULL。
 * @details 与 label_extractHref 同款解析（属性名 + 可选空白 + '=' +
 *          引号包裹的值），仅属性名不同（src vs href）。
 */
static XString* label_extractSrc(const char* tag)
{
    const char* s = XStrstr(tag, "src");
    const char* end;
    char quote;
    if (!s) return NULL;
    s += 3;
    while (*s == ' ' || *s == '\t') ++s;
    if (*s != '=') return NULL;
    ++s;
    while (*s == ' ' || *s == '\t') ++s;
    quote = *s;
    if (quote != '"' && quote != '\'') return NULL;
    ++s;
    end = XStrchr(s, quote);
    if (!end) return NULL;
    return XString_create_with_length_utf8(s, (size_t)(end - s));
}

/** @brief 解码 5 种 HTML 实体；返回消耗的字节数（含 ';'），0 表示非实体。 */
static int label_decodeEntity(const char* p, XChar* out)
{
    static const struct { const char* name; XChar ch; } kEntities[] = {
        { "amp", '&' }, { "lt", '<' }, { "gt", '>' },
        { "quot", '"' }, { "apos", '\'' }
    };
    const char* semi;
    int i, n;
    if (!p || p[0] != '&') return 0;
    semi = XStrchr(p, ';');
    if (!semi || semi - p > 8) return 0;
    n = (int)(semi - p) - 1; /* 不含 '&' 与 ';' */
    for (i = 0; i < (int)(sizeof(kEntities) / sizeof(kEntities[0])); ++i) {
        if ((int)XStrlen(kEntities[i].name) == n &&
            XStrncmp(p + 1, kEntities[i].name, (size_t)n) == 0) {
            if (out) *out = kEntities[i].ch;
            return n + 2;
        }
    }
    return 0;
}

/** @brief 关闭当前 <a> 链接并写入链接表（end<=start 或 href 空时丢弃）。 */
static void label_closeLink(XString* display, XLabelLinkRange** links,
                            int* count, int* cap, int* linkStart,
                            XString** href)
{
    XLabelLinkRange* arr;
    int end;
    if (!href || !*href || *linkStart < 0) {
        if (href && *href) { XClassDelete((XClass*)*href); *href = NULL; }
        if (linkStart) *linkStart = -1;
        return;
    }
    end = label_displayByteLen(display);
    if (end > *linkStart) {
        if (*count >= *cap) {
            int ncap = *cap ? *cap * 2 : 4;
            arr = (XLabelLinkRange*)XMemory_realloc(
                *links, sizeof(XLabelLinkRange) * (size_t)ncap,
                XMEMORY_TYPE_MULTIPOOL);
            if (arr) { *links = arr; *cap = ncap; }
        }
        if (*count < *cap) {
            (*links)[*count].m_start = *linkStart;
            (*links)[*count].m_end = end;
            (*links)[*count].m_href = *href;
            (*href) = NULL;
            ++(*count);
        }
    }
    if (*href) { XClassDelete((XClass*)*href); *href = NULL; }
    *linkStart = -1;
}

/** @brief 解析富文本（HTML 最小子集）生成显示文本与链接表。 */
static void label_parseHtml(XLabel* self, const char* utf8)
{
    XString* display = XString_create();
    XString* href = NULL;
    XLabelLinkRange* links = NULL;
    int linkCount = 0;
    int linkCap = 0;
    int linkStart = -1;
    const char* p = utf8;
    const char* srcEnd = utf8 ? utf8 + XStrlen(utf8) : NULL;
    label_freeImageRuns(self); /* 图片运行随本次重建整体替换 */
    while (p && p < srcEnd) {
        if (*p == '<') {
            const char* gt = XStrchr(p + 1, '>');
            char tag[64];
            int tlen;
            if (!gt) break; /* 无闭合 '>'：剩余按原文处理 */
            tlen = (int)(gt - (p + 1));
            if (tlen > 63) tlen = 63;
            XMemcpy(tag, p + 1, (size_t)tlen);
            tag[tlen] = '\0';
            if (label_tagIs(tag, "br") || label_tagIs(tag, "p") ||
                label_tagIsClose(tag, "p")) {
                XString_append_char(display, (XChar)'\n');
            } else if (label_tagIsClose(tag, "a")) {
                label_closeLink(display, &links, &linkCount, &linkCap,
                                &linkStart, &href);
            } else if (label_tagIs(tag, "a")) {
                XString* h = label_extractHref(tag);
                label_closeLink(display, &links, &linkCount, &linkCap,
                                &linkStart, &href);
                if (h) {
                    href = h;
                    linkStart = label_displayByteLen(display);
                }
            } else if (label_tagIs(tag, "img")) {
                /* [行内图片 2026-11-18] `<img src="URL">` 落成一个占位
                   字符（U+FFFC），并登记图片运行（URL + 占位偏移）；
                   资源解析与绘制见 label_resolveImages / 绘制路径。
                   src 缺失或为空 ⇒ 按「无图片」处理（占位也不落，避免
                   留下不可见的空占位）。 */
                XString* src = label_extractSrc(tag);
                if (src && !XString_isEmpty_base((const XContainer*)src)) {
                    label_addImageRun(self, label_displayByteLen(display), src);
                    XString_append_char(display, (XChar)LABEL_IMG_PLACEHOLDER);
                } else if (src) {
                    XClassDelete((XClass*)src);
                }
            }
            /* 其余标签直接剥离，内容保留 */
            p = gt + 1;
        } else if (*p == '&') {
            XChar ch = 0;
            int consumed = label_decodeEntity(p, &ch);
            if (consumed > 0) {
                XString_append_char(display, ch);
                p += consumed;
            } else {
                XString_append_char(display, (XChar)'&');
                ++p;
            }
        } else {
            int len = label_utf8len(p, (int)(srcEnd - p));
            XString_append_with_length_utf8(display, p, (size_t)len);
            p += len;
        }
    }
    label_closeLink(display, &links, &linkCount, &linkCap, &linkStart, &href);
    if (self->m_displayText) XClassDelete((XClass*)self->m_displayText);
    if (self->m_links) label_freeLinks(self);
    self->m_displayText = display;
    self->m_links = links;
    self->m_linkCount = linkCount;
    self->m_linkCapacity = linkCap;
}

/** @brief 解析 Markdown 最小子集（链接/强调/标题/换行）生成显示文本与链接表。 */
static void label_parseMarkdown(XLabel* self, const char* utf8)
{
    XString* display = XString_create();
    XString* href = NULL;
    XLabelLinkRange* links = NULL;
    int linkCount = 0;
    int linkCap = 0;
    int linkStart = -1;
    const char* p = utf8;
    const char* srcEnd = utf8 ? utf8 + XStrlen(utf8) : NULL;
    bool atLineStart = true;
    label_freeImageRuns(self); /* 图片运行随本次重建整体替换 */
    while (p && p < srcEnd) {
        if (*p == '\n') {
            XString_append_char(display, (XChar)'\n');
            ++p;
            atLineStart = true;
            continue;
        }
        if (atLineStart) {
            const char* q = p;
            int hashes = 0;
            while (*q == ' ') ++q;
            while (*q == '#') { ++hashes; ++q; }
            if (hashes > 0 && (*q == ' ' || *q == '\t' || *q == '\0')) {
                p = q;
                if (*p == ' ' || *p == '\t') ++p;
                atLineStart = false;
                continue;
            }
        }
        if (*p == '!' && p[1] == '[') {
            /* [行内图片 2026-11-18] Markdown 图片语法 `![alt](URL)`：
               替代文本不入正文，落成占位字符（U+FFFC）+ 图片运行。 */
            const char* close = XStrchr(p + 2, ']');
            if (close && close[1] == '(') {
                const char* paren = XStrchr(close + 2, ')');
                if (paren) {
                    XString* url = XString_create_with_length_utf8(
                        close + 2, (size_t)(paren - close - 2));
                    if (url && !XString_isEmpty_base((const XContainer*)url)) {
                        label_addImageRun(self, label_displayByteLen(display),
                                          url);
                        XString_append_char(display,
                                            (XChar)LABEL_IMG_PLACEHOLDER);
                    } else if (url) {
                        XClassDelete((XClass*)url);
                    }
                    p = paren + 1;
                    atLineStart = false;
                    continue;
                }
            }
        }
        if (*p == '[') {
            const char* close = XStrchr(p + 1, ']');
            if (close && close[1] == '(') {
                const char* paren = XStrchr(close + 2, ')');
                if (paren) {
                    XString* url = XString_create_with_length_utf8(
                        close + 2, (size_t)(paren - close - 2));
                    label_closeLink(display, &links, &linkCount, &linkCap,
                                    &linkStart, &href);
                    if (url) {
                        href = url;
                        linkStart = label_displayByteLen(display);
                        XString_append_with_length_utf8(
                            display, p + 1, (size_t)(close - p - 1));
                        label_closeLink(display, &links, &linkCount, &linkCap,
                                        &linkStart, &href);
                    }
                    p = paren + 1;
                    atLineStart = false;
                    continue;
                }
            }
        }
        if (*p == '*' || *p == '_' || *p == '`') {
            int mlen = (p[1] == *p) ? 2 : 1;
            const char* close;
            if (mlen == 2) {
                char pair[3] = { *p, *p, '\0' };
                close = XStrstr(p + mlen, pair);
            } else {
                close = XStrchr(p + mlen, *p);
            }
            if (close) {
                /* 剥掉两端强调标记，内容原样保留 */
                XString_append_with_length_utf8(
                    display, p + mlen, (size_t)(close - p - mlen));
                p = close + mlen;
                atLineStart = false;
                continue;
            }
        }
        {
            int len = label_utf8len(p, (int)(srcEnd - p));
            XString_append_with_length_utf8(display, p, (size_t)len);
            p += len;
            atLineStart = false;
        }
    }
    label_closeLink(display, &links, &linkCount, &linkCap, &linkStart, &href);
    if (self->m_displayText) XClassDelete((XClass*)self->m_displayText);
    if (self->m_links) label_freeLinks(self);
    self->m_displayText = display;
    self->m_links = links;
    self->m_linkCount = linkCount;
    self->m_linkCapacity = linkCap;
}

/* ==================== 伙伴助记符（对标 QLabel '&' 语义） ==================== */

/**
 * @brief      计算源偏移在去掉 '&' 后的文本中的映射位置。
 * @details    "&&" 折叠为一个字面 '&'（源 2 字节 → 结果 1 字节），单个
 *             '&' 删除；映射单调不减，可直接平移链接区间端点。
 *             对齐 qlabel.cpp:1477-1491 ensureTextPopulated 的删除循环
 *             （逐 '&' 删除并把紧随字符视作助记字符）。
 */
static int label_mnemonicMappedOffset(const char* src, int oldOffset)
{
    int i = 0;
    int o = 0;
    if (!src || oldOffset <= 0) return 0;
    while (i < oldOffset && src[i] != '\0') {
        if (src[i] == '&') {
            if (src[i + 1] == '&') {
                ++o;   /* 折叠：两个字符合成一个字面 '&' */
                i += 2;
                continue;
            }
            ++i;       /* 单个 '&'：删除 */
            continue;
        }
        ++o;
        ++i;
    }
    return o;
}

/**
 * @brief      按 Qt 助记符口径改写显示文本。
 * @details    仅当已设置伙伴且显示文本含 '&' 时执行：单个 '&' 删除，
 *             "&&" 折叠为字面 '&'；首个助记字符在结果文本中的 UTF-8
 *             字节位置记入 m_mnemonicStart/m_mnemonicLen 供绘制下划线；
 *             链接区间按删除映射平移。m_hasShortcut 只表示"原文含 '&'
 *             且存在伙伴"（对标 QLabelPrivate::hasShortcut，与是否成功
 *             登记快捷键解耦：本层不承载 Alt 修饰、空格助记符不登记，
 *             但下划线仍按 Qt 绘制——Qt 在助记符关闭平台上同样是
 *             hasShortcut 为真而 shortcutId 为空）。
 * @note       改写发生在链接表生成之后、控制器同步之前——显示文本、
 *             链接偏移、控制器文档三者保持同一坐标系。
 */
static void label_applyMnemonic(XLabel* self)
{
    const char* src;
    char* out;
    int len;
    int i = 0;
    int o = 0;
    int li;
    bool found = false;
    if (!self) return;
    if (!self->m_buddy || !self->m_isTextLabel || !self->m_displayText) return;
    src = XString_toUtf8(self->m_displayText);
    if (!src || !XStrchr(src, '&')) return;
    self->m_hasShortcut = true;
    len = (int)XStrlen(src);
    out = (char*)XMemory_malloc((size_t)len + 1u, XMEMORY_TYPE_HYBRID);
    if (!out) return; /* 分配失败：保留含 '&' 的显示文本，不中断显示 */
    while (i < len) {
        if (src[i] == '&') {
            if (src[i + 1] == '&') {
                out[o++] = '&';
                i += 2;
                continue;
            }
            ++i;
            if (!found) {
                found = true;
                if (i < len) {
                    int gl = label_utf8len(&src[i], len - i);
                    if (gl < 1) gl = 1;
                    if (o <= 0x7fff) self->m_mnemonicStart = (int16_t)o;
                    self->m_mnemonicLen = (int16_t)gl;
                }
            }
            continue;
        }
        out[o++] = src[i++];
    }
    out[o] = '\0';
    for (li = 0; li < self->m_linkCount; ++li) {
        int s = label_mnemonicMappedOffset(src, self->m_links[li].m_start);
        int e = label_mnemonicMappedOffset(src, self->m_links[li].m_end);
        if (e < s) e = s;
        self->m_links[li].m_start = s;
        self->m_links[li].m_end = e;
    }
    /* [行内图片 2026-11-18] '&' 改写会平移显示文本偏移：图片占位符
       偏移必须同口径重映射，否则图片画在错误位置。 */
    for (li = 0; li < self->m_imageRunCount; ++li) {
        self->m_imageRuns[li].m_offset =
            label_mnemonicMappedOffset(src, self->m_imageRuns[li].m_offset);
    }
    XString_assign_utf8(self->m_displayText, out);
    XMemory_free(out, XMEMORY_TYPE_HYBRID);
}

/** @brief 释放伙伴助记符快捷键绑定（断连后删除；删除路径自注销全局表）。 */
static void label_detachBuddyShortcut(XLabel* self)
{
    XShortcut* binding;
    if (!self || !self->m_buddyShortcut) return;
    binding = self->m_buddyShortcut;
    XObject_disconnect((XObject*)binding,
                         XSignal(XShortcut_activated_signal),
                         (XObject*)self, label_buddyShortcutSlot);
    XClassDelete((XClass*)binding);
    self->m_buddyShortcut = NULL;
}

/**
 * @brief      伙伴助记符激活槽（对标 QLabel::event 的 Shortcut 分支，
 *             qlabel.cpp:922-940）。
 * @details    ① 伙伴焦点策略非 NoFocus 时 setFocus(ShortcutFocusReason)；
 *             ② 伙伴是抽象按钮时改走 animateClick()（Qt 对
 *             QAbstractButton 的特化，不再单独 setFocus）；
 *             ③ 其余情况给伙伴所在窗口置 WA_KeyboardFocusChange。
 */
static void label_buddyShortcutSlot(XObject* receiver, XVarList* args)
{
    XLabel* self = (XLabel*)receiver;
    XWidget* buddy;
    (void)args;
    if (!self || !self->m_buddy) return;
    buddy = self->m_buddy;
    if (XWidget_focusPolicy(buddy) != XWidgetFocusPolicy_NoFocus)
        XWidget_setFocus_2(buddy, XFocusReason_Shortcut);
#if XABSTRACTBUTTON_ON
    if (XAbstractButton_isInstance((const XObject*)buddy)) {
        XAbstractButton_animateClick((XAbstractButton*)buddy);
        return;
    }
#endif /* XABSTRACTBUTTON_ON */
    {
        XWidget* win = XWidget_window(buddy);
        if (win)
            XWidget_setAttribute(win, XWidgetAttribute_KeyboardFocusChange,
                                 true);
    }
}

/**
 * @brief      从显示文本提取助记键码（对齐 QKeySequence::mnemonic 的字符口径）。
 * @details    Qt 6.8 qkeysequence.cpp:946-953 取 '&' 后首个可打印字符的
 *             QChar::toUpper() 码位作为 Qt::Key(...)（本机探针：
 *             "&Name"→Key 0x4e、"&!File"→0x21、"&1Open"→0x31、
 *             "&中abc"→0x4e2d、"& abc"→0x20、"&&Name"/"name&"→空序列）。
 *             XEvent.h 的 XKey 编码与 Qt 相同（<0x01000000 即 Unicode
 *             码位），故本函数直接返回大写化后的码位：任意可打印字符
 *             （含 CJK）都能登记，不再只限 ASCII 字母/数字。
 *             两个受限点：① ASCII 字母按平台按键归一做大写（X11/Win32
 *             后端把字母键统一上报为大写码位，见
 *             XPlatformNativeWindow_posix.c 问题 #32 归一）；非 ASCII
 *             字符不做大小写折叠——平台按键是 keysym 原值，折叠后反而
 *             永不命中。② 空格不登记：Qt 的助记序列是 Alt+Space，本层
 *             无修饰位承载（XShortcut 只有单键码，见文件头受限项），
 *             裸空格会被按钮的空格激活/文本输入语义吞掉。
 * @return     键码；无助记字符/控制字符/空格返回 0（不登记）。
 */
static int label_mnemonicKey(const XLabel* self)
{
    const char* text;
    uint32_t cp = 0;
    int len;
    if (!self || !self->m_hasShortcut || self->m_mnemonicLen < 1)
        return 0;
    if (!self->m_displayText || self->m_mnemonicStart < 0)
        return 0;
    text = XString_toUtf8(self->m_displayText);
    if (!text)
        return 0;
    len = label_utf8Codepoint(&text[self->m_mnemonicStart],
                              self->m_mnemonicLen, &cp);
    if (len <= 0)
        return 0;
    if (len == 1 && cp == 0xFFFDu)
        return 0; /* 非法 UTF-8 序列：按替换符处理，不登记 */
    if (cp >= (uint32_t)'a' && cp <= (uint32_t)'z')
        cp = cp - (uint32_t)'a' + (uint32_t)'A'; /* QChar::toUpper() */
    if (cp < 0x21u) return 0; /* 控制字符 / 空格：不登记（见上） */
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return 0;
    return (int)cp;
}

/**
 * @brief      按当前文本/伙伴重建助记符快捷键（对标 updateShortcut，
 *             qlabel.cpp:1164-1178）。
 * @details    XShortcut 键码表只承载单键（修饰位见 XShortcut.h），故按
 *             label_mnemonicKey 的「大写化 Unicode 码位」登记任意可打印
 *             助记符（ASCII 标点/数字/CJK 均已覆盖）；缺的只有 Qt 的
 *             Alt 前缀——那是 XShortcut 的修饰位缺口（见缺口台账），
 *             本层不伪造。
 *             [2026-11-28 shortcut-context] Qt 6.8 对齐：助记键登记走
 *             `QWidget::grabShortcut`（qwidget.cpp:11896-11903，qlabel.cpp
 *             :1176 的 updateShortcut 同款），owner = 本标签。X 侧无父级
 *             XShortcut 已被注册闸拒绝（qshortcut.cpp:125-128 告警不注册），
 *             故创建时即把标签作为 XObject parent 传入——m_parentWidget 在
 *             create 期就指向 owner（与 XAbstractButton 的绑定同款），注册
 *             闸放行，WindowShortcut 匹配以标签所在顶层窗口为锚。生命周期
 *             由本类管理（XWidget 析构自动回收子 XShortcut）。
 */
static void label_syncBuddyShortcut(XLabel* self)
{
    int key;
    XShortcut* binding;
    if (!self) return;
    label_detachBuddyShortcut(self);
    if (!self->m_buddy || !self->m_isTextLabel || !self->m_hasShortcut)
        return;
    key = label_mnemonicKey(self);
    if (key == 0)
        return;
    binding = XShortcut_create_2_ex(XCLASS_DEFAULT_MEMORY_TYPE, key,
                                    (XObject*)self);
    if (!binding)
        return;
    XObject_connect((XObject*)binding,
                      XSignal(XShortcut_activated_signal),
                      (XObject*)self, label_buddyShortcutSlot,
                      XConnectionType_Direct);
    self->m_buddyShortcut = binding;
}

/** @brief 按生效文本格式重新生成显示文本与链接表。 */
static void label_rebuildDisplay(XLabel* self)
{
    const char* src;
    if (!self) return;
    self->m_hasShortcut = false;
    self->m_mnemonicStart = -1;
    self->m_mnemonicLen = 0;
    if (!self->m_text || XString_isEmpty_base((const XContainer*)self->m_text)) {
        if (!self->m_displayText)
            self->m_displayText = XString_create();
        if (self->m_displayText)
            XString_assign_utf8(self->m_displayText, "");
        label_freeLinks(self);
        label_freeImageRuns(self);
        label_syncBuddyShortcut(self);
        label_syncTextControl(self);
        return;
    }
    src = XString_toUtf8(self->m_text);
    if (self->m_effectiveTextFormat == XLabelTextFormat_RichText)
        label_parseHtml(self, src);
    else if (self->m_effectiveTextFormat == XLabelTextFormat_MarkdownText)
        label_parseMarkdown(self, src);
    else {
        if (!self->m_displayText)
            self->m_displayText = XString_create();
        if (self->m_displayText)
            XString_assign_utf8(self->m_displayText, src);
        label_freeLinks(self);
        label_freeImageRuns(self);
    }
    /* 助记符改写：显示文本/链接偏移在同步控制器前落到同一坐标系。 */
    label_applyMnemonic(self);
    /* [行内图片 2026-11-18] 显示文本定稿后解析图片资源（经内持文档的
       loadResource 链路 ⇒ 文档级 provider 被调用），并算出显示尺寸。 */
    label_resolveImages(self);
    /* 显示文本/链接表重建后同步控制器文档与锚点注册表（宿主接线）。 */
    label_syncBuddyShortcut(self);
    label_syncTextControl(self);
}

/* ==================== 内容清理（对标 QLabelPrivate::clearContents） ==================== */

/** @brief 释放全部显示内容并退出文本模式；m_text/m_displayText 保留空串。 */
static void label_clearContents(XLabel* self);

/* [movie 帧回调 2026-10-25] 对标 qlabel.cpp:1190-1220 movieUpdated/
 * movieResized：帧推进→按帧矩形重绘（不动 sizeHint，防逐帧布局抖动）；
 * 帧尺寸变化→失效提示并重排。此前 setMovie 从不连接信号，动画永久
 * 冻结在首帧（三路审计·内容维度 F2 实证）。 */
static void label_movieUpdatedSlot(XObject* receiver, XVarList* args)
{
    XLabel* self = (XLabel*)receiver;
    (void)args;
    /* Qt 按帧矩形局部重绘（qlabel.cpp:1207 q->update(r)）；此处整件
     * 重绘：帧矩形入参解析依赖 XVarList 形参布局，整件更新的成本
     * （一张 210x70 悬浮图级的脏区）可接受，换取对信号形参零耦合。 */
    if (!self || !self->m_movie) return;
    XWidget_update((XWidget*)self);
}

static void label_movieResizedSlot(XObject* receiver, XVarList* args)
{
    XLabel* self = (XLabel*)receiver;
    (void)args;
    if (!self) return;
    label_updateLabel(self);
}

/** @brief 影片 destroyed 自摘槽（对标 QLabelPrivate::movieDestroyed）。
 * @details Qt 以 `QPointer<QMovie>` 持有影片（qlabel_p.h:94）⇒ 影片先销毁时
 *          `QLabel::movie()` 返回 **nullptr**；本框架是**裸借用指针**
 *          （XLabel.h:259），若不做自摘，影片销毁后 `movie()` 返回悬垂指针，
 *          且 `label_sizeForWidth`（.c:2169-2178）会**解引用它**⇒ 用-after-free。
 *          故按伙伴的同款模式（label_buddyDestroyedSlot，.c:4152）接线：
 *          destroyed 发射帧上把借用指针清空并重排显示。
 * @note 〔2026-11-21 主线程 Qt 对齐〕本槽与 `XLabel_setMovie` 的 destroyed 连接
 *       是「一致」判定成立的必要条件（矩阵该行原记「一致」但缺 QPointer 语义）。
 */
static void label_movieDestroyedSlot(XObject* receiver, XVarList* args)
{
    XLabel* self = (XLabel*)receiver;
    XObject* sender;
    (void)args;
    if (!self) return;
    sender = XObject_sender(receiver);
    if (!sender || (XMovie*)sender != self->m_movie) return;
    self->m_movie = NULL;
    /* 影片没了 ⇒ 内容回到「无内容」态（Qt 同款：movie 销毁后 QLabel 不再持有内容）。 */
    label_updateLabel(self);
}

static void label_clearContents(XLabel* self)
{
    if (!self) return;
    /* 对标 QLabelPrivate::clearContents：hasShortcut=false + releaseShortcut
       （qlabel.cpp:1263-1277）。伙伴指针保留（Qt 同款：clear() 不清 buddy）。 */
    label_detachBuddyShortcut(self);
    self->m_hasShortcut = false;
    self->m_mnemonicStart = -1;
    self->m_mnemonicLen = 0;
    if (self->m_text) XString_assign_utf8(self->m_text, "");
    if (self->m_displayText) XString_assign_utf8(self->m_displayText, "");
    label_freeLinks(self);
    label_freeImageRuns(self);
    if (self->m_picture) {
        XClassDelete(self->m_picture);
        self->m_picture = NULL;
    }
    /* [2026-10-20 启动即报错根修·框架侧防线] m_pixmap 是内嵌值类型：
     * 标签尚未 XLabel_init 时其虚表为空，XClassDeinit 会走进
     * 「虚表为 NULL」的报告分支（XClass.c ArgIsNULL_report）刷错误——
     * 典型触发：控件在初始化完成前就收到信号（如选项卡插入页签即发
     * currentChanged，槽写尚未初始化的状态标签）。虚表为空即视为
     * 从未初始化，无需析构。 */
    if (!XClassIsVtableNull(&self->m_pixmap))
        XClassDeinit(&self->m_pixmap);
    /* [movie 信号摘链 2026-10-25] 借用的影片在换内容/析构时断开帧/尺
     * 寸信号（Qt clearContents 断开连接同款，qlabel.cpp:1279-1283）：
     * 影片生命周期独立于标签，不断链则帧回调打入已清空的标签。 */
    if (self->m_movie) {
        XObject_disconnect((XObject*)self->m_movie,
                             XSignal(XMovie_updated_signal),
                             (XObject*)self, label_movieUpdatedSlot);
        XObject_disconnect((XObject*)self->m_movie,
                             XSignal(XMovie_resized_signal),
                             (XObject*)self, label_movieResizedSlot);
        /* [2026-11-21 主线程] destroyed 自摘链一并摘（影片先销毁时不得留悬垂连接）。 */
        XObject_disconnect((XObject*)self->m_movie,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)self, label_movieDestroyedSlot);
    }
    self->m_movie = NULL;
    self->m_isTextLabel = false;
    self->m_pressedLink = -1;
    self->m_textSelecting = false;
    /* 选区/悬停状态归控制器：清空文档（连带清锚点注册表与选区）。 */
    if (self->m_textControl) {
        XTextControl_clear(self->m_textControl);
        if (self->m_textControl->m_highlightedAnchor) {
            XFree_System(self->m_textControl->m_highlightedAnchor);
            self->m_textControl->m_highlightedAnchor = NULL;
        }
    }
}

/** @brief 释放链接数组及其 href 字符串。 */
void label_freeLinks(XLabel* self)
{
    int i;
    if (!self) return;
    if (self->m_links) {
        for (i = 0; i < self->m_linkCount; ++i) {
            if (self->m_links[i].m_href)
                XClassDelete((XClass*)self->m_links[i].m_href);
        }
        XMemory_free(self->m_links, XMEMORY_TYPE_MULTIPOOL);
        self->m_links = NULL;
    }
    self->m_linkCount = 0;
    self->m_linkCapacity = 0;
}

/* ==================== 富文本图片运行（<img src> 解析与渲染） ==================== */

/**
 * @brief 释放图片运行表（URL 字符串与缩放后的图像）。
 * @details 与链接表同款「拥有即释放」口径：URL 串与缩放图像都是标签
 *          自己的副本（缩放图像由资源载荷拷贝而来，不借用外部生命周期）。
 */
static void label_freeImageRuns(XLabel* self)
{
    int i;
    if (!self) return;
    if (self->m_imageRuns) {
        for (i = 0; i < self->m_imageRunCount; ++i) {
            if (self->m_imageRuns[i].m_url)
                XClassDelete((XClass*)self->m_imageRuns[i].m_url);
            if (self->m_imageRuns[i].m_image)
                XClassDelete((XClass*)self->m_imageRuns[i].m_image);
        }
        XMemory_free(self->m_imageRuns, XMEMORY_TYPE_MULTIPOOL);
        self->m_imageRuns = NULL;
    }
    self->m_imageRunCount = 0;
    self->m_imageRunCapacity = 0;
}

/**
 * @brief 追加一条图片运行（接管 url 所有权）。
 * @param offset 占位符在显示文本中的字节偏移。
 * @param url    图片 URL（**所有权转移**给运行表；可为 NULL=忽略）。
 */
static void label_addImageRun(XLabel* self, int offset, XString* url)
{
    XLabelImageRun* arr;
    int cap;
    if (!self || !url) return;
    if (self->m_imageRunCount >= self->m_imageRunCapacity) {
        cap = self->m_imageRunCapacity ? self->m_imageRunCapacity * 2 : 4;
        arr = (XLabelImageRun*)XMemory_realloc(
            self->m_imageRuns, sizeof(XLabelImageRun) * (size_t)cap,
            XMEMORY_TYPE_MULTIPOOL);
        if (!arr) {
            XClassDelete((XClass*)url);
            return;
        }
        self->m_imageRuns = arr;
        self->m_imageRunCapacity = cap;
    }
    if (self->m_imageRunCount < self->m_imageRunCapacity) {
        XLabelImageRun* run = &self->m_imageRuns[self->m_imageRunCount];
        run->m_offset = offset;
        run->m_url = url;
        run->m_image = NULL;
        run->m_width = 0;
        run->m_height = 0;
        ++self->m_imageRunCount;
    } else {
        XClassDelete((XClass*)url);
    }
}

/**
 * @brief 查找起始于指定字节偏移的图片运行。
 * @return 命中返回运行记录（借用）；未命中返回 NULL。
 */
static const XLabelImageRun* label_imageRunAt(const XLabel* self, int offset)
{
    int i;
    if (!self || !self->m_imageRuns) return NULL;
    for (i = 0; i < self->m_imageRunCount; ++i) {
        if (self->m_imageRuns[i].m_offset == offset)
            return &self->m_imageRuns[i];
    }
    return NULL;
}

/**
 * @brief 把标签自存的资源提供者透传给内持文档（对标 Qt 的
 *        `d->control->document()->setResourceProvider(provider)`，
 *        qlabel.cpp:1363-1369；建控件时透传见 :1533-1534）。
 * @details 解析链只认**文档侧**的 provider（label_resolveImageResource →
 *          XTextDocument_loadResource → xtd_resourceAskProvider 读文档的
 *          m_resourceProvider）⇒ 标签自存字段必须同步透传，否则「getter
 *          返回提供者、解析却取不到资源」自相矛盾（拷贝路径尤其：副本
 *          持有自己的控制器与文档）。
 */
#if XTEXTDOCUMENT_ON
static void label_forwardResourceProvider(XLabel* self)
{
    XTextDocument* doc;
    if (!self) return;
    doc = self->m_textControl ? XTextControl_document(self->m_textControl)
                              : NULL;
    if (!doc) return;
    XTextDocument_setResourceProvider(doc, self->m_resourceProvider,
                                      self->m_resourceProviderUserData);
}
#endif /* XTEXTDOCUMENT_ON */

/**
 * @brief 经内持文档解析图片资源（对标 Qt 由控件文档解析富文本资源）。
 * @details 走 XTextDocument_loadResource 的完整链路（文档级 provider →
 *          进程级默认 provider → 抓取回调 → 本地文件）；标签自存的
 *          provider 已由 label_forwardResourceProvider 透传到该文档
 *          （对标 qlabel.cpp:1363-1369）。
 * @return 命中的图像（**借用**：文档资源表或提供者载荷）；未命中 NULL。
 */
static const XImage* label_resolveImageResource(const XLabel* self,
                                                 const char* url)
{
#if XTEXTDOCUMENT_ON
    XTextDocument* doc;
    const void* res;
    if (!self || !url || !*url) return NULL;
    doc = self->m_textControl ? XTextControl_document(self->m_textControl)
                              : NULL;
    if (!doc) return NULL;
    res = XTextDocument_loadResource(doc, XTDResourceType_ImageResource, url);
    return res ? (const XImage*)res : NULL;
#else
    (void)self;
    (void)url;
    return NULL;
#endif
}

/**
 * @brief 解析全部图片运行并算出显示尺寸（内容构建阶段调用）。
 * @details 显示尺寸口径：等比缩放到**高度不超过行高**（行内图片不越过
 *          行框），宽度上限 16 倍行高（超宽图片按比例再缩），**不放大小
 *          图**（小图保持原始像素）。缩放结果存进标签**持有的 XImage**；
 *          其像素缓冲与提供者载荷是**引用计数共享（COW）**而非深拷贝
 *          （同尺寸时 XImage_scaled 走 XClassCopy 隐式共享，见
 *          XImage.c:4591-4595 / VXImage_copy）——所有权安全（XImageData
 *          原子引用计数，XImage.c:584），但**不是**独立副本。
 */
static void label_resolveImages(XLabel* self)
{
    int i;
    int lineH;
    int maxW;
    if (!self || !self->m_imageRuns) return;
    lineH = label_lineHeight(self);
    if (lineH <= 0) lineH = 1;
    maxW = lineH * 16;
    for (i = 0; i < self->m_imageRunCount; ++i) {
        XLabelImageRun* run = &self->m_imageRuns[i];
        const XImage* src;
        const char* url;
        int sw, sh, tw, th;
        if (run->m_image) {
            XClassDelete((XClass*)run->m_image);
            run->m_image = NULL;
        }
        run->m_width = 0;
        run->m_height = 0;
        url = run->m_url ? XString_toUtf8(run->m_url) : NULL;
        if (!url || !*url) continue;
        src = label_resolveImageResource(self, url);
        if (!src) continue;
        sw = XImage_width(src);
        sh = XImage_height(src);
        if (sw <= 0 || sh <= 0) continue;
        tw = sw;
        th = sh;
        if (sh > lineH) {
            /* 高度超行框：按比例缩（宽高同比例）。 */
            tw = (int)((long long)sw * lineH / sh);
            th = lineH;
        }
        if (tw > maxW) {
            th = (int)((long long)th * maxW / tw);
            tw = maxW;
        }
        if (tw <= 0 || th <= 0) continue;
        {
            XImage* scaled = XImage_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
            if (!scaled) continue;
            XImage_scaled(src, tw, th, 0 /*IgnoreAspectRatio*/, 1 /*Smooth*/, scaled);
            run->m_image = scaled;
            run->m_width = tw;
            run->m_height = th;
        }
    }
}

/* ==================== 文本断行布局（复用 XPainter 区间测宽） ==================== */

/** @brief 把一个单词按可用宽度硬切为多行，返回末行起始偏移（相对
 *  start 的字节位未消费尾段的起点，供调用方贪心续行），*outLastWidth
 *  = 末行真实宽。
 *  [宽度模型统一 2026-10-25] 此前按『均匀字形宽 8*scale』计数断行，
 *  而词宽测量/绘制走 XPainter_textWidthRange 真实逐码点步进——轮廓
 *  字体下 CJK 字形步进约为点阵宽的 2 倍，硬切行画出约 2 倍可用宽的
 *  内容（右缘裁字），且 m_width 记录仅为画宽一半 → 对齐偏移、命中
 *  测试越界（渲染维度审计 F1）。改为逐码点累加真实步进断行，行宽
 *  与绘制同源。 */
static int label_emitHardBreak(const XLabel* self, const char* utf8,
                               int start, int end,
                               int availWidth, const XFont* font,
                               LabelLine* lines, int* count, int cap,
                               int* outLastStart, int* outLastWidth)
{
    int p = start;
    int lineStart = start;
    int lineWidth = 0;
    int emitted = 0;
    while (p < end) {
        int gl = label_utf8len(&utf8[p], end - p);
        int glyphW;
        if (gl <= 0) break;
        glyphW = label_measureRange(self, font, utf8, p, p + gl);
        if (lineWidth > 0 && lineWidth + glyphW > availWidth) {
            if (*count < cap) {
                lines[*count].m_start = lineStart;
                lines[*count].m_end = p;
                lines[*count].m_width = lineWidth;
                ++(*count);
            }
            ++emitted;
            lineStart = p;
            lineWidth = 0;
        }
        lineWidth += glyphW;
        p += gl;
    }
    if (lineStart == start && emitted == 0) {
        /* 单字都放不下（availWidth 极窄）：整词退为一行，防死循环。 */
        if (*count < cap) {
            lines[*count].m_start = start;
            lines[*count].m_end = end;
            lines[*count].m_width =
                label_measureRange(self, font, utf8, start, end);
            ++(*count);
        }
        if (outLastStart) *outLastStart = end;
        if (outLastWidth) *outLastWidth = 0;
        return 0;
    }
    if (outLastStart) *outLastStart = lineStart;
    if (outLastWidth) *outLastWidth = lineWidth;
    return 0;
}

/* ==================== 断行机会（对齐 Qt QTextLayout 的 CJK 断行） ==================== */

/**
 * @brief      解码 s 处 UTF-8 码点。
 * @details    非法/截断序列按 1 字节 + U+FFFD 返回（与 XTextUtf8_seqLen
 *             的「只推进不越界」口径一致），供断行判定读取码点而不
 *             改变既有字节扫描行为。
 * @return     消耗的字节数；s 为 NULL、remain<1 或遇 NUL 返回 0。
 */
static int label_utf8Codepoint(const char* s, int remain, uint32_t* out)
{
    unsigned char c0;
    uint32_t cp;
    int len;
    int i;
    if (out) *out = 0xFFFDu;
    if (!s || remain < 1 || s[0] == '\0') return 0;
    c0 = (unsigned char)s[0];
    if (c0 < 0x80u) {
        if (out) *out = (uint32_t)c0;
        return 1;
    }
    len = label_utf8len(s, remain);
    if (len < 2 || len > 4) return 1; /* 非法首字节/续字节 */
    cp = (uint32_t)(c0 & (unsigned char)(0xFFu >> (len + 1)));
    for (i = 1; i < len; ++i) {
        unsigned char cc = (unsigned char)s[i];
        if ((cc & 0xC0u) != 0x80u) return 1; /* 截断的续字节 */
        cp = (cp << 6) | (uint32_t)(cc & 0x3Fu);
    }
    /* 过长编码/代理区/超范围：按非法字符处理。 */
    if ((len == 2 && cp < 0x80u) || (len == 3 && cp < 0x800u) ||
        (len == 4 && cp < 0x10000u) || cp > 0x10FFFFu ||
        (cp >= 0xD800u && cp <= 0xDFFFu))
        return 1;
    if (out) *out = cp;
    return len;
}

/** @brief 码点是否属于 CJK 文字区间（含假名/谚文/全角形式）。
 *  @details 对齐 Qt QTextLayout 的 CJK 断行机会来源：这些区间在
 *           Unicode Line_Break 中为 ID（表意文字）等类，两侧均可断行。
 *           不收录 U+3000（表意空格）：本实现只把 ASCII 空格当词间
 *           分隔，收录后它会变成独立单字单元（无害，但不必要）。 */
static bool label_codepointIsCjk(uint32_t cp)
{
    return (cp >= 0x1100u && cp <= 0x11FFu) ||   /* 谚文字母 */
           (cp >= 0x2E80u && cp <= 0x2FFFu) ||   /* CJK 部首补充 */
           (cp >= 0x3001u && cp <= 0x303Fu) ||   /* CJK 标点（不含 U+3000） */
           (cp >= 0x3040u && cp <= 0x33FFu) ||   /* 假名/注音/韩文兼容/CJK 兼容 */
           (cp >= 0x3400u && cp <= 0x4DBFu) ||   /* CJK 扩展 A */
           (cp >= 0x4E00u && cp <= 0x9FFFu) ||   /* CJK 统一表意文字 */
           (cp >= 0xA000u && cp <= 0xA4CFu) ||   /* 彝文 */
           (cp >= 0xA960u && cp <= 0xA97Fu) ||   /* 谚文字母扩展 A */
           (cp >= 0xAC00u && cp <= 0xD7FFu) ||   /* 谚文音节 + 扩展 B */
           (cp >= 0xF900u && cp <= 0xFAFFu) ||   /* CJK 兼容表意文字 */
           (cp >= 0xFE10u && cp <= 0xFE1Fu) ||   /* 竖排形式 */
           (cp >= 0xFE30u && cp <= 0xFE4Fu) ||   /* CJK 兼容形式 */
           (cp >= 0xFF00u && cp <= 0xFFEFu) ||   /* 半角/全角形式 */
           (cp >= 0x20000u && cp <= 0x2FA1Fu);   /* 扩展 B..兼容补充 */
}

/** @brief 行首禁则：该码点不得出现在行首（Unicode Line_Break 的 CL/CP/SY）。
 *  @details 句读、闭括号、中点/半角句读不落行首——必须粘在前一字符后
 *           （Qt 断行「好，」不拆行，本机 Qt 6.8 探针：宽度 30px 时
 *           「你好，世界。测试」切成 [你][好，][世][界。][测试]）。
 *           实心斜线族（U+002F 等，Unicode SY 类）同样粘前字：探针
 *           "菜单/中央标签/左右停靠面板" @12px 切成 [菜][单/][中]…，
 *           '/' 从不落行首。 */
static bool label_codepointNoBreakBefore(uint32_t cp)
{
    switch (cp) {
    case 0x002F: case 0x2044: case 0x2215:          /* / ⁄ ∕（SY） */
    case 0x3001: case 0x3002:                       /* 、。 */
    case 0x3009: case 0x300B: case 0x300D:          /* 〉》」 */
    case 0x300F: case 0x3011: case 0x3015:          /* 』】〕 */
    case 0x3017: case 0x3019: case 0x301B:          /* 〗〙〛 */
    case 0x301F:                                    /* 〟 */
    case 0x30FB:                                    /* ・（NS 类） */
    case 0xFF01: case 0xFF09: case 0xFF0C:          /* ！）， */
    case 0xFF0E: case 0xFF1A: case 0xFF1B:          /* ．：； */
    case 0xFF1F: case 0xFF3D: case 0xFF5D:          /* ？］｝ */
    case 0xFF61: case 0xFF63: case 0xFF64: case 0xFF65: /* ｡｣､･ */
        return true;
    default:
        return false;
    }
}

/** @brief 行尾禁则：该码点不得出现在行尾（Unicode Line_Break 的 OP）。
 *  @details 开括号不落行尾——必须与后一字符同处一行。 */
static bool label_codepointNoBreakAfter(uint32_t cp)
{
    switch (cp) {
    case 0x3008: case 0x300A: case 0x300C:          /* 〈《「 */
    case 0x300E: case 0x3010: case 0x3014:          /* 『【〔 */
    case 0x3016: case 0x3018: case 0x301A:          /* 〖〘〚 */
    case 0xFF08: case 0xFF3B: case 0xFF5B:          /* （［｛ */
    case 0xFF62:                                    /* ｢ */
        return true;
    default:
        return false;
    }
}

/** @brief 两个相邻码点之间是否允许断行（Qt QTextLayout 的断行机会子集）。 */
static bool label_breakAllowedBetween(uint32_t prev, uint32_t cur)
{
    if (label_codepointNoBreakBefore(cur)) return false;
    if (label_codepointNoBreakAfter(prev)) return false;
    /* CJK 字符（或与 CJK 相邻的拉丁词边界）可断：探针实测
     * "ab中文cd" 在 30px 宽下切成 [ab中][文cd]——CJK 与拉丁相邻处
     * 也是断行机会。 */
    return label_codepointIsCjk(prev) || label_codepointIsCjk(cur);
}

/**
 * @brief      取 [from,end) 内的下一个「不可断单元」。
 * @details    单元 = 断行机会之间的最短片段：空格分隔的拉丁词整词，
 *             CJK 单字，以及按行首/行尾禁则粘在相邻字上的标点。
 *             跳过前置空格（空格只作为单元间隔的宽度，由调用方用
 *             XPainter_textWidthRange 量取，与绘制同源）。
 * @return     有单元返回 true 并写出 [*outStart,*outEnd)；无返回 false。
 */
static bool label_nextBreakUnit(const char* utf8, int from, int end,
                                int* outStart, int* outEnd)
{
    uint32_t prev = 0;
    int p = from;
    int len;
    if (!utf8 || !outStart || !outEnd) return false;
    while (p < end && utf8[p] == ' ') ++p;
    if (p >= end) return false;
    *outStart = p;
    len = label_utf8Codepoint(&utf8[p], end - p, &prev);
    if (len <= 0) return false;
    p += len;
    while (p < end) {
        uint32_t cp = 0;
        if (utf8[p] == ' ') break;
        len = label_utf8Codepoint(&utf8[p], end - p, &cp);
        if (len <= 0) break;
        if (label_breakAllowedBetween(prev, cp)) break;
        prev = cp;
        p += len;
    }
    *outEnd = p;
    return true;
}

/** @brief 对 [start,end) 段做贪心断行（按不可断单元；超宽单元硬切）。 */
static void label_layoutSegment(const XLabel* self, const char* utf8,
                                int start, int end,
                                int availWidth, bool wrap, const XFont* font,
                                LabelLine* lines, int* count, int cap)
{
    int p = start;
    int lineStart = start;
    int lineWidth = 0;
    int lastUnitEnd = start;
    bool haveUnit = false;
    int unitStart = 0;
    int unitEnd = 0;
    int startCount = *count;
    if (!wrap) {
        if (*count < cap) {
            lines[*count].m_start = start;
            lines[*count].m_end = end;
            lines[*count].m_width =
                label_measureRange(self, font, utf8, start, end);
            ++(*count);
        }
        return;
    }
    while (label_nextBreakUnit(utf8, p, end, &unitStart, &unitEnd)) {
        int unitWidth = label_measureRange(self, font, utf8, unitStart,
                                           unitEnd);
        if (availWidth <= 0) {
            /* 宽度 0：每个不可断单元一行（Qt 在 sizeForWidth(0) 下按
             * 断行机会逐段：拉丁词=整词、CJK=单字，句读粘前字；本机
             * Qt 6.8 探针：CJK 换行标签 minimumSizeHint 宽=单字宽
             * 12px，而整串未断时 96px）。 */
            if (haveUnit) {
                if (*count < cap) {
                    lines[*count].m_start = lineStart;
                    lines[*count].m_end = lastUnitEnd;
                    lines[*count].m_width = lineWidth;
                    ++(*count);
                }
            }
            lineStart = unitStart;
            lineWidth = unitWidth;
            lastUnitEnd = unitEnd;
            haveUnit = true;
        } else if (!haveUnit) {
            if (unitWidth > availWidth) {
                /* [贪心续行 2026-10-25] 硬切末行的剩余空间交给后续词
                 * 继续填充（此前强制 haveWord=false 另起新行，行数比
                 * Qt 的贪心填充偏多——渲染维度审计 F8）。 */
                int lastStart = unitStart;
                int lastWidth = 0;
                label_emitHardBreak(self, utf8, unitStart, unitEnd,
                                    availWidth,
                                    font, lines, count, cap,
                                    &lastStart, &lastWidth);
                lastUnitEnd = unitEnd;
                lineStart = lastStart;
                lineWidth = lastWidth;
                haveUnit = (lineStart < unitEnd);
            } else {
                lineStart = unitStart;
                lineWidth = unitWidth;
                lastUnitEnd = unitEnd;
                haveUnit = true;
            }
        } else {
            /* 单元间隔宽度按文本实测（空格数×字宽的旧口径在比例字体
             * 下与绘制不同源；CJK 相邻单元间隔为 0）。 */
            int gap = label_measureRange(self, font, utf8, lastUnitEnd,
                                         unitStart);
            if (lineWidth + gap + unitWidth > availWidth) {
                if (*count < cap) {
                    lines[*count].m_start = lineStart;
                    lines[*count].m_end = lastUnitEnd;
                    lines[*count].m_width = lineWidth;
                    ++(*count);
                }
                lineStart = unitStart;
                lineWidth = unitWidth;
                lastUnitEnd = unitEnd;
            } else {
                lineWidth += gap + unitWidth;
                lastUnitEnd = unitEnd;
            }
        }
        p = unitEnd;
    }
    if (haveUnit) {
        if (*count < cap) {
            lines[*count].m_start = lineStart;
            lines[*count].m_end = lastUnitEnd;
            lines[*count].m_width = lineWidth;
            ++(*count);
        }
    } else if (*count == startCount) {
        /* 空段（全空白/空行）保底一行；本段已由超宽单元硬切产出过行时
         * 不再追加空行（否则极窄宽度下每段多出一行——CJK 单字单元
         * 宽度 > availWidth 时必现）。 */
        if (*count < cap) {
            lines[*count].m_start = lineStart;
            lines[*count].m_end = lineStart;
            lines[*count].m_width = 0;
            ++(*count);
        }
    }
}

/** @brief 按可用宽度把显示文本切分为行（分配行数组，调用方负责释放）。 */
static int label_layout(const XLabel* self, const char* utf8, int availWidth,
                        bool wrap,
                        const XFont* font, LabelLine** outLines)
{
    int len = (int)XStrlen(utf8);
    int cap = len + 1;
    int count = 0;
    int segStart = 0;
    LabelLine* lines;
    if (cap < 1) cap = 1;
    /* 文本长度决定布局行数组大小；超过固定多级池最大块时回退系统分配。 */
    lines = (LabelLine*)XMemory_malloc(
        sizeof(LabelLine) * (size_t)cap, XMEMORY_TYPE_HYBRID);
    if (!lines) { if (outLines) *outLines = NULL; return 0; }
    while (1) {
        int segEnd = segStart;
        while (segEnd < len && utf8[segEnd] != '\n') ++segEnd;
        label_layoutSegment(self, utf8, segStart, segEnd, availWidth, wrap,
                            font, lines, &count, cap);
        if (segEnd >= len) break;
        segStart = segEnd + 1;
    }
    if (count == 0) {
        lines[0].m_start = 0;
        lines[0].m_end = 0;
        lines[0].m_width = 0;
        count = 1;
    }
    if (outLines) *outLines = lines;
    return count;
}

/** @brief 计算文本块尺寸（max 行宽 x 行数*16）。 */
static void label_textBlockSize(const XLabel* self, int layoutWidth,
                                bool wrap, int* outWidth, int* outHeight)
{
    LabelLine* lines;
    int n, i, w = 0;
    const char* utf8;
    if (!self || !self->m_displayText) {
        if (outWidth) *outWidth = 0;
        if (outHeight) *outHeight = label_lineHeight(self);
        return;
    }
    utf8 = XString_toUtf8(self->m_displayText);
    {
        XFont font = XWidget_font((XWidget*)self);
        n = label_layout(self, utf8, layoutWidth, wrap, &font, &lines);
        XClassDeinit(&font);
        /* 单次析构（2026-10-25 收敛）：此前同栈连析两次，正确性
       依赖 VXFont_deinit 幂等 + 空指针守护的脆弱组合（内容维度
       审计 F6），且多付一次虚调用。 */
    }
    for (i = 0; i < n; ++i)
        if (lines[i].m_width > w) w = lines[i].m_width;
    if (outWidth) *outWidth = w;
    if (outHeight) *outHeight = n * label_lineHeight(self);
    XMemory_free(lines, XMEMORY_TYPE_HYBRID);
}

/* ==================== 尺寸计算（对标 QLabelPrivate::sizeForWidth） ==================== */

/** @brief 按 Qt 6.8 sizeForWidth 语义计算标签内容尺寸。 */
static XSize label_sizeForWidth(const XLabel* self, int w)
{
    XSize out;
    XMargins cm;
    int contentsMarginWidth, contentsMarginHeight;
    int hextra, vextra, m, maxW;
    XRect br;
    XAlignments align;
    bool wrap;
    if (!self) { XSize_init(&out, 0, 0); return out; }
    if (w >= 0 && XWidget_minimumWidth((XWidget*)self) > 0 &&
        w < XWidget_minimumWidth((XWidget*)self))
        w = XWidget_minimumWidth((XWidget*)self);
    cm = XWidget_contentsMargins((XWidget*)self);
    contentsMarginWidth = cm.left + cm.right;
    contentsMarginHeight = cm.top + cm.bottom;
    hextra = 2 * self->m_margin;
    vextra = hextra;
    XRect_init(&br, 0, 0, 0, 0);
    align = label_visualAlignment(self, self->m_alignment);
    if (!XPixmap_isNull(&self->m_pixmap)) {
        br.width = XPixmap_width(&self->m_pixmap);
        br.height = XPixmap_height(&self->m_pixmap);
    } else if (self->m_picture && !XPicture_isNull(self->m_picture)) {
        br = XPicture_boundingRect(self->m_picture);
#if XMOVIE_ON
    } else if (self->m_movie) {
        XPixmap pm;
        XMemset(&pm, 0, sizeof(pm)); /* 裸栈清零：防 init 的 vtable 探测把前序帧残留误判为已初始化而释放陈旧 m_data */
        XPixmap_init(&pm);
        XMovie_currentPixmap(self->m_movie, &pm);
        if (!XPixmap_isNull(&pm)) {
            br.width = XPixmap_width(&pm);
            br.height = XPixmap_height(&pm);
        }
        XClassDeinit(&pm);
#endif /* XMOVIE_ON */
    } else if (self->m_isTextLabel) {
        m = self->m_indent;
        if (m < 0 && XFrame_frameWidth((XFrame*)self))
            m = label_advance(self) - self->m_margin * 2; /* fm.horizontalAdvance('x') - margin*2 */
        if (m > 0) {
            if ((align & XAlignment_Left) || (align & XAlignment_Right))
                hextra += m;
            if ((align & XAlignment_Top) || (align & XAlignment_Bottom))
                vextra += m;
        }
        wrap = self->m_wordWrap != false;
        if (wrap) {
            int layoutWidth;
            if (w >= 0)
                layoutWidth = w - hextra - contentsMarginWidth;
            else {
                maxW = XWidget_maximumWidth((XWidget*)self);
                layoutWidth = (label_advance(self) * 80 < maxW)
                                  ? label_advance(self) * 80 : maxW;
                layoutWidth -= (hextra + contentsMarginWidth);
            }
            if (layoutWidth < 0) layoutWidth = 0;
            label_textBlockSize(self, layoutWidth, true, &br.width, &br.height);
            if (w < 0) {
                /* golden-ratio 收缩启发式：对齐 qlabel.cpp:593-596 的
                 * **两个独立**判定——第二步用原始 w/4 重排，而不是嵌在
                 * 第一步里（此前嵌套导致"首步不中但次步条件成立"的文本
                 * 不收窄，sizeHint 偏宽）。 */
                int lineH = label_lineHeight(self);
                if (br.height < 4 * lineH && br.width > layoutWidth / 2)
                    label_textBlockSize(self, layoutWidth / 2, true,
                                        &br.width, &br.height);
                if (br.height < 2 * lineH && br.width > layoutWidth / 4)
                    label_textBlockSize(self, layoutWidth / 4, true,
                                        &br.width, &br.height);
            }
        } else {
            label_textBlockSize(self, -1, false, &br.width, &br.height);
        }
    } else {
        /* 空标签：平均字宽 x 行高（含字号缩放） */
        br.width = label_advance(self);
        br.height = label_lineHeight(self);
    }
    out.width = br.width + hextra + contentsMarginWidth;
    out.height = br.height + vextra + contentsMarginHeight;
    {
        XSize mins = XWidget_minimumSize((XWidget*)self);
        if (out.width < mins.width) out.width = mins.width;
        if (out.height < mins.height) out.height = mins.height;
    }
    return out;
}

/* ==================== 绘制几何（对齐 + 缩进 + 换行） ==================== */

/** @brief 计算文本块绘制几何（供绘制与命中测试共用）。 */
static void label_computeLayout(const XLabel* self, const XRect* cr,
                                LabelLayout* out)
{
    int availWidth = cr->width;
    int indent, m;
    int textH;
    int yo;
    XAlignments align = label_visualAlignment(self, self->m_alignment);
    const char* utf8;
    if (!out) return;
    out->m_lines = NULL;
    out->m_lineCount = 0;
    XRect_init(&out->m_rect, cr->x, cr->y, cr->width, cr->height);
    if (!self->m_isTextLabel || !self->m_displayText) return;
    utf8 = XString_toUtf8(self->m_displayText);
    indent = self->m_indent;
    /* 对齐 qlabel.cpp:1438-1440 QLabelPrivate::documentRect：绘制侧自动
     * 缩进是 horizontalAdvance('x')/2 - margin（测量侧 sizeForWidth 用的
     * 是 advance('x') - margin*2，Qt 两处本就不同源；绘制侧不得沿用测量
     * 公式，否则带边框标签的首行缩进比 Qt 宽一倍）。 */
    if (indent < 0 && XFrame_frameWidth((XFrame*)self))
        indent = label_advance(self) / 2 - self->m_margin;
    m = indent;
    if (m > 0 && ((align & XAlignment_Left) || (align & XAlignment_Right)))
        availWidth -= m;
    if (availWidth < 0) availWidth = 0;
    {
        XFont font = XWidget_font((XWidget*)self);
        out->m_lineCount = label_layout(self, utf8,
                                        self->m_wordWrap ? availWidth : -1,
                                        self->m_wordWrap, &font,
                                        &out->m_lines);
        XClassDeinit(&font);
        /* 单次析构（2026-10-25 收敛）：此前同栈连析两次，正确性
       依赖 VXFont_deinit 幂等 + 空指针守护的脆弱组合（内容维度
       审计 F6），且多付一次虚调用。 */
    }
    textH = out->m_lineCount * label_lineHeight(self);
    out->m_rect.x = cr->x;
    if (m > 0 && (align & XAlignment_Left)) out->m_rect.x += m;
    out->m_rect.width = availWidth;
    yo = 0;
    if (align & XAlignment_VCenter) {
        yo = (cr->height - textH) / 2;
        if (yo < 0) yo = 0;
    } else if (align & XAlignment_Bottom) {
        yo = cr->height - textH;
        if (yo < 0) yo = 0;
    }
    /* [Qt 对齐 qlabel.cpp:1443-1451 documentRect] 顶/底对齐时垂直缩进
     * 生效（cr 顶/底各扣 indent）；VCenter 不扣（Qt 同款，两侧此前
     * 唯一的测量-绘制分叉点——渲染维度审计 F4）。 */
    if (m > 0) {
        if (align & XAlignment_Top)
            yo += m;
        else if (align & XAlignment_Bottom)
            yo -= m;
        if (yo < 0) yo = 0;
    }
    out->m_rect.y = cr->y + yo;
    out->m_rect.height = textH;
}

/** @brief 返回某一行的水平起点（按对齐计算）。 */
static int label_lineX(const LabelLayout* layout, int index, XAlignments align)
{
    int x = layout->m_rect.x;
    int lw = (index >= 0 && index < layout->m_lineCount)
                 ? layout->m_lines[index].m_width : 0;
    if (align & XAlignment_Right)
        x = layout->m_rect.x + layout->m_rect.width - lw;
    else if (align & XAlignment_HCenter)
        x = layout->m_rect.x + (layout->m_rect.width - lw) / 2;
    return x;
}

/* ==================== 逐字形绘制（选择高亮 / 链接着色） ==================== */

/** @brief 绘制一行文本：选中段高亮、链接着色/下划线，逐字形输出。
 *  @param mnStart 助记字符在本行文本中的绝对字节偏移（-1 无）。
 *  @param mnLen   助记字符 UTF-8 字节长度（0 无）。
 *  @details 助记字符画下划线（对齐 QLabel 以 TextShowMnemonic 绘制时的
 *           SH_UnderlineShortcut 外观；'&' 已在显示文本生成阶段移除，
 *           此处只负责下划线）。 */
static void label_drawLine(const XLabel* self, XPainter* painter,
                           const char* utf8,
                           int start, int end, int x, int baselineY,
                           int utf16Offset, int selStart, int selEnd,
                           const XLabelLinkRange* links, int linkCount,
                           int mnStart, int mnLen,
                           uint32_t textColor, uint32_t hlBg, uint32_t hlFg,
                           uint32_t linkColor)
{
    const XFont* fnt;
    int p = start;
    int gx = x;
    int u16 = utf16Offset;
    float scale;
    int fallbackAdvance;
    int descent;
    XFontBitmapInfo bitmapInfo;
    fnt = XPainter_font(painter);
    XMemset(&bitmapInfo, 0, sizeof(bitmapInfo));
    bitmapInfo.m_width = XFONT8X16_WIDTH;
    bitmapInfo.m_height = XFONT8X16_HEIGHT;
    bitmapInfo.m_ascent = XFONT8X16_ASCENT;
    bitmapInfo.m_descent = XFONT8X16_DESCENT;
    bitmapInfo.m_rowBytes = 1;
    bitmapInfo.m_bpp = 1;
    if (fnt)
        (void)label_faceBitmapInfo(fnt, &bitmapInfo);
    scale = (fnt ? (float)(XFont_pixelSize(fnt) > 0 ? XFont_pixelSize(fnt) : bitmapInfo.m_height) /
                    (float)(bitmapInfo.m_height > 0 ? bitmapInfo.m_height : 1) : 1);
    if (!(scale > 0.0f)) scale = 1.0f;
    fallbackAdvance = label_scaledMetricValue(bitmapInfo.m_width, scale);
    descent = label_scaledMetricValue(bitmapInfo.m_descent, scale);
    while (p < end) {
        int glyphLen = label_utf8len(&utf8[p], end - p);
        int glyphAdvance;
        int u16len;
        int li;
        bool selected;
        bool inLink;
        uint32_t color;
        const XLabelImageRun* run;
        if (glyphLen <= 0) break;
        /* [行内图片 2026-11-18] 占位符位置画图片（不画占位字符本身）：
           底边与行的下沿对齐（= 基线 + 下沉量），高度不超过行高。 */
        run = label_imageRunAt(self, p);
        if (run && run->m_image) {
            int iy = baselineY + descent - run->m_height;
            XPainter_drawImage(painter, run->m_image, gx, iy);
            gx += run->m_width;
            u16 += label_utf16len(&utf8[p]);
            p += glyphLen;
            continue;
        }
        glyphAdvance = label_glyphAdvance(fnt, &utf8[p], glyphLen,
                                          fallbackAdvance);
        u16len = label_utf16len(&utf8[p]);
        selected = (selStart >= 0) &&
                   (u16 < selEnd) && (u16 + u16len > selStart);
        inLink = false;
        for (li = 0; li < linkCount; ++li) {
            if (p >= links[li].m_start && p + glyphLen <= links[li].m_end) {
                inLink = true;
                break;
            }
        }
        if (selected) {
            XRect r = { gx, baselineY - label_scaledMetricValue(
                                      bitmapInfo.m_ascent, scale),
                        glyphAdvance,
                        label_scaledMetricValue(bitmapInfo.m_height, scale) };
            XPainter_fillRect(painter, &r, hlBg);
            color = hlFg;
        } else if (inLink) {
            color = linkColor;
        } else {
            color = textColor;
        }
        XPainter_drawGlyph(painter, gx, baselineY,
                          &utf8[p], color);
        if (mnLen > 0 && p == mnStart) {
            /* 助记符下划线：1 个逻辑像素厚、贴基线下方（字形 descent 内）。 */
            XRect ul;
            ul.x = gx;
            ul.y = baselineY + 1;
            ul.width = glyphAdvance;
            ul.height = label_scaledMetricValue(1, scale);
            XPainter_fillRect(painter, &ul, color);
        }
        gx += glyphAdvance;
        p += glyphLen;
        u16 += u16len;
    }
}

/** @brief 在给定客户区绘制文本内容（对齐/缩进/换行/选择/链接）。 */
static void label_drawTextContent(XLabel* self, XPainter* painter,
                                  const XRect* cr)
{
    LabelLayout layout;
    const char* utf8;
    int i, utf16pos, prevByte;
    int selStart, selEnd;
    int visTopSelf = -0x40000000, visBotSelf = 0x3FFFFFFF;
    uint32_t textColor, hlBg, hlFg, linkColor;
    if (!self->m_isTextLabel || !self->m_displayText) return;
    label_computeLayout(self, cr, &layout);
    if (layout.m_lineCount <= 0 || !layout.m_lines) return;
    utf8 = XString_toUtf8(self->m_displayText);
    /* 选区状态归控制器：绘制端只读区间（状态迁、绘制调用留壳）。 */
    label_ctlSelectionUtf16(self, &selStart, &selEnd);
    textColor = label_color(self, label_foregroundRole(self));
    hlBg = label_color(self, XPaletteColorRole_Highlight);
    hlFg = label_color(self, XPaletteColorRole_HighlightedText);
    linkColor = label_color(self, XPaletteColorRole_Link);
    {
        XFont font = XWidget_font((XWidget*)self);
        XPainter_setFont(painter, &font);
        XClassDeinit(&font);
        /* 单次析构（2026-10-25 收敛）：此前同栈连析两次，正确性
       依赖 VXFont_deinit 幂等 + 空指针守护的脆弱组合（内容维度
       审计 F6），且多付一次虚调用。 */
    }
    /* [视口外行剔除 2026-10-31] 长文本标签（滚动区内容，行数可达数百）
     * 每帧对**全部行**逐字形发起 GPU draw call——视口外的行被裁剪丢弃
     * 但 CPU 提交开销照付（实测 269 行 × ~30 字形 × ~7.5µs ≈ 60ms/帧，
     * 移动/缩放窗口时整帧 paint 被其占满）。可见带取 painter 裁剪
     * （clipRect→region→表面三级回退）经平移变换换算到行坐标系；
     * 复杂变换保守不剔除。坐标全程 painter 状态直读，无跨层换算。 */
    {
        const XRect* dclip = &painter->m_state.m_clipRect;
        XRect eff = *dclip;
        XImageTransform ctr;
        int visTop = -0x40000000, visBot = 0x3FFFFFFF;
        if (eff.width <= 0 || eff.height <= 0)
            XRegion_boundingRect(&painter->m_state.m_clipRegion, &eff);
        XPainter_combinedTransform(painter, &ctr);
        if (eff.width > 0 && eff.height > 0)
        {
            if (ctr.m11 == 1.0f && ctr.m22 == 1.0f &&
                ctr.m12 == 0.0f && ctr.m21 == 0.0f)
            {
                /* 恒等或纯平移（dx/dy）：行坐标 = 设备 y - dy。 */
                visTop = eff.y - (int)ctr.dy;
                visBot = eff.y + eff.height - (int)ctr.dy;
            }
        }
        visTopSelf = visTop;
        visBotSelf = visBot;
    }
    /* [行间偏移 2026-11-11] 行区间只含本行字形；行间被跳过的字节
     * （软换行处的空格、硬换行的 '\n'）必须计入 UTF-16 偏移，否则第
     * 2 行起的选区高亮/链接着色整体左移（selStart/selEnd 是**整串**显示
     * 文本的 UTF-16 偏移，见 label_ctlSelectionUtf16）。CJK 断行没有
     * 空格间隔，但显式 '\n' 与拉丁软换行路径都依赖本修正。 */
    utf16pos = 0;
    prevByte = 0;
    for (i = 0; i < layout.m_lineCount; ++i) {
        int x = label_lineX(&layout, i,
                            label_visualAlignment(self, self->m_alignment));
        int top = layout.m_rect.y + i * label_lineHeight(self);
        int baselineY = top + label_ascent(self);
        utf16pos += label_utf16lenRange(utf8, prevByte,
                                        layout.m_lines[i].m_start);
        /* 行带与可见带不相交 → 整行跳过（偏移累计照走：选区/链接
         * 命中按整串偏移计算，与是否绘制无关）。 */
        {
            int lh = label_lineHeight(self);
            if (top + lh <= visTopSelf || top >= visBotSelf)
            {
                utf16pos += label_utf16lenRange(utf8,
                                                layout.m_lines[i].m_start,
                                                layout.m_lines[i].m_end);
                prevByte = layout.m_lines[i].m_end;
                continue;
            }
        }
        label_drawLine(self, painter, utf8,
                       layout.m_lines[i].m_start, layout.m_lines[i].m_end,
                       x, baselineY, utf16pos, selStart, selEnd,
                       self->m_links, self->m_linkCount,
                       self->m_hasShortcut ? (int)self->m_mnemonicStart : -1,
                       self->m_hasShortcut ? (int)self->m_mnemonicLen : 0,
                       textColor, hlBg, hlFg, linkColor);
        utf16pos += label_utf16lenRange(utf8,
                                        layout.m_lines[i].m_start,
                                        layout.m_lines[i].m_end);
        prevByte = layout.m_lines[i].m_end;
    }
    XMemory_free(layout.m_lines, XMEMORY_TYPE_HYBRID);
}

/* ==================== 链接命中测试 ==================== */

/** @brief 返回位置处命中的链接索引；未命中返回 -1。 */
static int label_hitLinkAt(const XLabel* self, const XPoint* pos)
{
    XRect cr;
    LabelLayout layout;
    int lineIndex, glyphIndex, byte, g;
    const char* utf8;
    int li;
    if (!self || !pos || !self->m_isTextLabel || !self->m_displayText ||
        self->m_linkCount <= 0)
        return -1;
    cr = XWidget_contentsRect((XWidget*)self);
    cr.x += self->m_margin;
    cr.y += self->m_margin;
    cr.width -= self->m_margin * 2;
    cr.height -= self->m_margin * 2;
    if (cr.width <= 0 || cr.height <= 0) return -1;
    label_computeLayout(self, &cr, &layout);
    if (layout.m_lineCount <= 0 || !layout.m_lines) return -1;
    if (pos->y < layout.m_rect.y ||
        pos->y >= layout.m_rect.y + layout.m_rect.height) {
        XMemory_free(layout.m_lines, XMEMORY_TYPE_HYBRID);
        return -1;
    }
    {
        int lineHeight = label_lineHeight(self);
        lineIndex = lineHeight > 0
            ? (pos->y - layout.m_rect.y) / lineHeight : 0;
    }
    if (lineIndex < 0 || lineIndex >= layout.m_lineCount) {
        XMemory_free(layout.m_lines, XMEMORY_TYPE_HYBRID);
        return -1;
    }
    utf8 = XString_toUtf8(self->m_displayText);
    {
        int x = label_lineX(&layout, lineIndex,
                            label_visualAlignment(self, self->m_alignment));
        int lw = layout.m_lines[lineIndex].m_width;
        if (pos->x < x || pos->x >= x + lw) {
            XMemory_free(layout.m_lines, XMEMORY_TYPE_HYBRID);
            return -1;
        }
        {
            XFont font = XWidget_font((XWidget*)self);
            int cursor = x;
            int byteAt = layout.m_lines[lineIndex].m_start;
            glyphIndex = 0;
            while (byteAt < layout.m_lines[lineIndex].m_end) {
                int glyphLen = label_utf8len(
                    &utf8[byteAt],
                    layout.m_lines[lineIndex].m_end - byteAt);
                int glyphWidth;
                const XLabelImageRun* run;
                if (glyphLen <= 0) break;
                /* [行内图片 2026-11-18] 图片占位按其显示宽计入（与绘制
                   同口径），否则命中位置会偏移。 */
                run = label_imageRunAt(self, byteAt);
                glyphWidth = run ? run->m_width
                                 : label_glyphAdvance(
                                       &font, &utf8[byteAt], glyphLen,
                                       label_advance(self));
                if (pos->x < cursor + glyphWidth / 2)
                    break;
                cursor += glyphWidth;
                byteAt += glyphLen;
                ++glyphIndex;
            }
            /* R-72 根因：XClassDeinit 曾错放循环体内，首次迭代即析构
               深拷贝字体，后续字形退回默认字库度量使命中位置漂移；
               现移出循环，仅在度量全程结束后析构一次。 */
            XClassDeinit(&font);
        }
    }
    byte = layout.m_lines[lineIndex].m_start;
    g = 0;
    while (g < glyphIndex && byte < layout.m_lines[lineIndex].m_end) {
        int l = label_utf8len(&utf8[byte],
                              layout.m_lines[lineIndex].m_end - byte);
        if (l <= 0) break;
        byte += l;
        ++g;
    }
    for (li = 0; li < self->m_linkCount; ++li) {
        if (byte >= self->m_links[li].m_start &&
            byte < self->m_links[li].m_end) {
            XMemory_free(layout.m_lines, XMEMORY_TYPE_HYBRID);
            return li;
        }
    }
    XMemory_free(layout.m_lines, XMEMORY_TYPE_HYBRID);
    return -1;
}

/* ==================== 文本选择定位（鼠标拖选 / 键盘扩展选择） ==================== */

/** @brief 把自定义绘制几何中的起点转化为当前行的字形个数。 */
static int label_glyphCountForRange(const char* utf8, int start, int end)
{
    int p = start, n = 0;
    if (!utf8) return 0;
    while (p < end) {
        int l = label_utf8len(&utf8[p], end - p);
        if (l <= 0 || p + l > end) break;
        ++n;
        p += l;
    }
    return n;
}

/** @brief 把字形位置转换为 UTF-16 码元偏移。 */
static int label_glyphIndexToUtf16(const char* utf8, int start, int end,
                                   int glyphIndex)
{
    int p = start;
    int u16 = 0;
    int g = 0;
    if (!utf8 || end < start) return 0;
    while (g < glyphIndex && p < end) {
        int l = label_utf8len(&utf8[p], end - p);
        if (l <= 0) break;
        u16 += label_utf16len(&utf8[p]);
        p += l;
        ++g;
    }
    return u16;
}

/** @brief 返回鼠标位置命中的 UTF-16 文本偏移（含行首前 / 行尾后裁剪）。 */
static int label_posToUtf16(const XLabel* self, const XPoint* pos)
{
    XRect cr;
    LabelLayout layout;
    int lineIndex, glyphIndex, lineGlyphs, total;
    int byte, x, lw, g;
    const char* utf8;
    if (!self || !pos || !self->m_isTextLabel || !self->m_displayText)
        return 0;
    if (XString_length_base((XContainer*)self->m_displayText) == 0)
        return 0;
    cr = XWidget_contentsRect((XWidget*)self);
    cr.x += self->m_margin;
    cr.y += self->m_margin;
    cr.width -= self->m_margin * 2;
    cr.height -= self->m_margin * 2;
    if (cr.width <= 0 || cr.height <= 0) return 0;
    label_computeLayout(self, &cr, &layout);
    utf8 = XString_toUtf8(self->m_displayText);
    if (layout.m_lineCount <= 0 || !layout.m_lines) {
        total = (int)XString_length_base((XContainer*)self->m_displayText);
        return total;
    }
    if (pos->y < layout.m_rect.y) {
        total = (int)XString_length_base((XContainer*)self->m_displayText);
        XMemory_free(layout.m_lines, XMEMORY_TYPE_HYBRID);
        return 0;
    }
    if (pos->y >= layout.m_rect.y + layout.m_rect.height) {
        total = (int)XString_length_base((XContainer*)self->m_displayText);
        XMemory_free(layout.m_lines, XMEMORY_TYPE_HYBRID);
        return total;
    }
    lineIndex = (pos->y - layout.m_rect.y) / label_lineHeight(self);
    if (lineIndex < 0 || lineIndex >= layout.m_lineCount) {
        total = (int)XString_length_base((XContainer*)self->m_displayText);
        XMemory_free(layout.m_lines, XMEMORY_TYPE_HYBRID);
        return total;
    }
    x = label_lineX(&layout, lineIndex,
                    label_visualAlignment(self, self->m_alignment));
    lw = layout.m_lines[lineIndex].m_width;
    lineGlyphs = label_glyphCountForRange(utf8,
                                          layout.m_lines[lineIndex].m_start,
                                          layout.m_lines[lineIndex].m_end);
    if (pos->x < x)
        glyphIndex = 0;
    else if (pos->x >= x + lw)
        glyphIndex = lineGlyphs;
    else {
        XFont font = XWidget_font((XWidget*)self);
        int cursor = x;
        int p = layout.m_lines[lineIndex].m_start;
        glyphIndex = 0;
        while (p < layout.m_lines[lineIndex].m_end) {
            int glyphLen = label_utf8len(
                &utf8[p], layout.m_lines[lineIndex].m_end - p);
            int glyphWidth;
            const XLabelImageRun* run;
            if (glyphLen <= 0) break;
            /* [行内图片 2026-11-18] 图片占位按其显示宽计入（与绘制同源）。 */
            run = label_imageRunAt(self, p);
            glyphWidth = run ? run->m_width
                             : label_glyphAdvance(
                                   &font, &utf8[p], glyphLen,
                                   label_advance(self));
            if (pos->x < cursor + glyphWidth / 2)
                break;
            cursor += glyphWidth;
            p += glyphLen;
            ++glyphIndex;
        }
        /* R-72 同款根因：deinit 曾错放循环体内，首迭代后字体即被析构、
           后续字形按默认字库度量漂移；移出循环仅析构一次。 */
        XClassDeinit(&font);
        if (glyphIndex > lineGlyphs) glyphIndex = lineGlyphs;
    }
    byte = layout.m_lines[lineIndex].m_start;
    g = 0;
    while (g < glyphIndex && byte < layout.m_lines[lineIndex].m_end) {
        int l = label_utf8len(&utf8[byte],
                              layout.m_lines[lineIndex].m_end - byte);
        if (l <= 0) break;
        byte += l;
        ++g;
    }
    total = (int)XString_length_base((XContainer*)self->m_displayText);
    {
        int prefix = 0;
        int li;
        for (li = 0; li < lineIndex; ++li)
            prefix += label_utf16lenRange(utf8,
                                          layout.m_lines[li].m_start,
                                          layout.m_lines[li].m_end);
        prefix += label_glyphIndexToUtf16(utf8,
                                          layout.m_lines[lineIndex].m_start,
                                          layout.m_lines[lineIndex].m_end,
                                          g);
        XMemory_free(layout.m_lines, XMEMORY_TYPE_HYBRID);
        if (prefix > total) prefix = total;
        return prefix;
    }
}

/** @brief 依据锚点把当前 UTF-16 位置更新为选择范围。 */
static void label_selectFromAnchor(XLabel* self, int pos)
{
    label_extendSelectionTo(self, pos);
    XWidget_update((XWidget*)self);
}

/** @brief 判断 UTF-16 码元是否属于双击选词时的“词字符”。
 *  @details ASCII 字母、数字和下划线按 Qt 文本控制器的常见词边界处理；
 *           非 ASCII 字符整体视为词字符，但 CJK/全角标点区间按分隔符处理。
 *           该轻量分类不依赖平台 Unicode 数据库，适合嵌入式构建。 */
static bool label_isWordUnit(uint16_t unit)
{
    if ((unit >= (uint16_t)'a' && unit <= (uint16_t)'z') ||
        (unit >= (uint16_t)'A' && unit <= (uint16_t)'Z') ||
        (unit >= (uint16_t)'0' && unit <= (uint16_t)'9') ||
        unit == (uint16_t)'_')
        return true;
    if (unit < 0x80u)
        return false;
    /* 常见 CJK 与全角标点范围不属于词字符；其余非 ASCII 码元（包括
       汉字、假名和代理项）连续选择，确保 UTF-16 代理对不会被截断。 */
    if ((unit >= 0x3000u && unit <= 0x303Fu) ||
        (unit >= 0xFE30u && unit <= 0xFE6Fu) ||
        (unit >= 0xFF00u && unit <= 0xFF65u))
        return false;
    return true;
}

/** @brief 双击选中当前位置所在词（对标 QTextControl::selectWord）。
 *  @details 词字符分类与词扩展保留在壳（控制器公开面暂无逐位置词选
 *           入口，且其字节级词分类与标签既有 UTF-16 分类在 CJK/全角
 *           标点区间不等价——登记为缺口，见迁移报告）；词选结果写入
 *           控制器光标：锚点=词首、位置=词尾，使 selectedText()、绘制
 *           高亮以及后续 Shift 方向键都复用控制器同一状态。 */
static void label_selectWordAt(XLabel* self, int pos)
{
    const uint16_t* utf16;
    size_t total;
    int start;
    int end;
    bool word;
    if (!self || !self->m_isTextLabel || !self->m_displayText)
        return;
    utf16 = XString_toUtf16(self->m_displayText);
    total = XString_toUtf16_length(self->m_displayText);
    if (!utf16 || total == 0)
        return;
    if (pos < 0) pos = 0;
    if ((size_t)pos >= total) pos = (int)total - 1;
    word = label_isWordUnit(utf16[pos]);
    /* 双击空格/标点时，若左侧紧邻词字符，Qt 会把光标落点归入左词；
       否则选中当前位置的单个分隔码元，避免产生空选择。 */
    if (!word && pos > 0 && label_isWordUnit(utf16[pos - 1])) {
        --pos;
        word = true;
    }
    start = pos;
    end = pos + 1;
    if (word) {
        while (start > 0 && label_isWordUnit(utf16[start - 1]))
            --start;
        while ((size_t)end < total && label_isWordUnit(utf16[end]))
            ++end;
    }
    /* 锚点放词首（setCursorSelection 第二参为 anchor），使后续键盘
       移动把光标视为词尾，符合 QTextCursor 在双击选词后的方向键
       扩展语义。 */
    label_setCursorSelection(self, label_utf16ToByte(self, end),
                             label_utf16ToByte(self, start));
    self->m_textSelecting = false;
    XWidget_update((XWidget*)self);
}

/* ==================== 内容绘制（像素图/绘图记录/影片/文本） ==================== */

/** @brief 在客户区按对齐绘制像素图（scaledContents 时拉伸填满）。 */
static void label_drawPixmap(XLabel* self, XPainter* painter,
                             const XPixmap* pm, const XRect* cr)
{
    XImage image;
    XPixmap scaledPm;
    XMemset(&scaledPm, 0, sizeof(scaledPm)); /* 裸栈清零：防 init 的 vtable 探测把前序帧残留误判为已初始化而释放陈旧 m_data */
    int x, y, w, h;
    if (!self || !painter || !pm || !cr || XPixmap_isNull(pm)) return;
    w = XPixmap_width(pm);
    h = XPixmap_height(pm);
    if (w <= 0 || h <= 0) return;
    if (self->m_scaledContents) {
        if (cr->width <= 0 || cr->height <= 0) return;
        XPixmap_init(&scaledPm);
        XImage_init(&image);
        XPixmap_scaled(pm, cr->width, cr->height, 0, 0, &scaledPm);
        XPixmap_toImage(&scaledPm, &image);
        XPainter_drawImage(painter, &image, cr->x, cr->y);
        XClassDeinit(&image);
        XClassDeinit(&scaledPm);
        return;
    }
    x = cr->x;
    y = cr->y;
    XAlignments align = label_visualAlignment(self, self->m_alignment);
    if (align & XAlignment_Right)
        x = cr->x + cr->width - w;
    else if (align & XAlignment_HCenter)
        x = cr->x + (cr->width - w) / 2;
    if (align & XAlignment_Bottom)
        y = cr->y + cr->height - h;
    else if (align & XAlignment_VCenter)
        y = cr->y + (cr->height - h) / 2;
    XImage_init(&image);
    XPixmap_toImage(pm, &image);
    XPainter_drawImage(painter, &image, x, y);
    XClassDeinit(&image);
}

/** @brief 在客户区绘制像素图/绘图记录/影片/文本（对标 QLabel::paintEvent 内容部分）。 */
static void label_drawContent(XLabel* self, XPainter* painter)
{
    XRect cr;
    if (!self || !painter) return;
    cr = XWidget_contentsRect((XWidget*)self);
    cr.x += self->m_margin;
    cr.y += self->m_margin;
    cr.width -= self->m_margin * 2;
    cr.height -= self->m_margin * 2;
#if XMOVIE_ON
    if (self->m_movie) {
        XPixmap pm;
        XMemset(&pm, 0, sizeof(pm)); /* 裸栈清零：防 init 的 vtable 探测把前序帧残留误判为已初始化而释放陈旧 m_data */
        XPixmap_init(&pm);
        XMovie_currentPixmap(self->m_movie, &pm);
        if (!XPixmap_isNull(&pm))
            label_drawPixmap(self, painter, &pm, &cr);
        XClassDeinit(&pm);
    } else
#endif /* XMOVIE_ON */
    if (!XPixmap_isNull(&self->m_pixmap)) {
        label_drawPixmap(self, painter, &self->m_pixmap, &cr);
    } else if (self->m_picture && !XPicture_isNull(self->m_picture)) {
        XPicture_play(self->m_picture, painter);
    } else if (self->m_isTextLabel) {
        label_drawTextContent(self, painter, &cr);
    }
}

/* ==================== 虚槽实现（对标 QLabel 事件/复制/移动/析构） ==================== */

/** @brief 事件入口：离开/隐藏时清空悬停链接状态，随后交父类处理。 */
static bool VXLabel_event(XWidget* self, XEvent* event)
{
    XLabel* label = (XLabel*)self;
    XEventType type = event ? XEvent_type(event) : XEVENT_TYPE_NONE;
    if (type == XEVENT_TYPE_LEAVE || type == XEVENT_TYPE_HIDE) {
        if (label) {
            /* 悬停链接状态归控制器（m_highlightedAnchor，按 href 去重）；
               离开/隐藏时若仍有悬停链接，补发空串 linkHovered 并还原
               光标（发射点仍为壳公开信号，转发同 Qt QLabel 转接）。 */
            if (label->m_textControl &&
                label->m_textControl->m_highlightedAnchor &&
                label->m_textControl->m_highlightedAnchor[0]) {
                XFree_System(label->m_textControl->m_highlightedAnchor);
                label->m_textControl->m_highlightedAnchor = NULL;
                label_emitHoverLeave(label);
                XWidget_unsetCursor((XWidget*)label);
                /* 链接高亮属悬停外观：离开即标脏抹掉屏上高亮残留。
                 * 本类未声明 XWidgetAttribute_Hover（普通文本标签无悬
                 * 停样式，不得因 ENTER/LEAVE 整体标脏），清理真实发
                 * 生时在此显式补一次（原先依赖 VXWidget_event LEAVE
                 * 分支的无条件 update）。 */
                XWidget_update((XWidget*)label);
            }
            label->m_pressedLink = -1;
        }
    }
    return XClass_Parent(XFrame, EXObject_Event,
                         bool(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 变更事件：字体/样式/内容矩形变化重排文本，调色板变化下发
 *         控制器，随后交父类处理（对齐 qlabel.cpp:1374-1389 changeEvent）。 */
static void VXLabel_changeEvent(XWidget* self, XEvent* event)
{
    XEventType type = event ? XEvent_type(event) : XEVENT_TYPE_NONE;
    XLabel* label = (XLabel*)self;
    if (type == XEVENT_TYPE_FONT_CHANGE ||
        type == XEVENT_TYPE_APPLICATION_FONT_CHANGE ||
        type == XEVENT_TYPE_CONTENTS_RECT_CHANGE ||
        type == XEVENT_TYPE_STYLE_CHANGE) {
        label_updateLabel(label);
    } else if (type == XEVENT_TYPE_PALETTE_CHANGE && label &&
               label->m_textControl) {
        /* Qt：PaletteChange 时把控件调色板下发给文本控制器（控制器持有
           一份供其内部文档/光标绘制使用的调色板副本）。 */
        XPalette palette = XWidget_palette(self);
        XTextControl_setPalette(label->m_textControl, &palette);
    }
    XClass_Parent(XFrame, EXWidget_ChangeEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 绘制事件：在 paintDevice 上平移裁剪后调用 drawContents。 */
static void VXLabel_paintEvent(XWidget* self, XEvent* event)
{
#if !XPALETTE_ON || !XWINDOWEVENT_ON
    (void)self;
    (void)event;
    return;
#else
    XImage* image;
    XPoint offset;
    XPainter painter;
#if XPAINTER_CLIP_ON
    XPaintEvent* pe;
    XRect clip;
#endif
    if (!self || !event || XEvent_type(event) != XEVENT_TYPE_PAINT) return;
#if XPAINTER_CLIP_ON
    pe = (XPaintEvent*)event;
#endif
    image = XWidget_paintImage(self);
    if (!image) return;
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) {
        XPainter_deinit(&painter);
        return;
    }
    offset = XWidget_paintOffset(self);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
#if XPAINTER_CLIP_ON
    clip = XPaintEvent_rect(pe);
    XPainter_setClipRect(&painter, &clip, XPainterClipOperation_ReplaceClip);
#endif
    /* 对标 Qt QWidgetPrivate::paintBackground（qwidget.cpp 绘制管线在
     * 内容绘制前回填背景角色色）：autoFillBackground 置位时先以背景
     * 角色（缺省 Window）色填充控件矩形，再绘内容——修复 night #9：
     * 效果页基线标签设钢蓝 Window 底色 + autoFillBackground(true) 后
     * 仍恒白底，此前该标志仅被 XWidget 默认绘制槽消费，XLabel 自绘
     * 路径从未回填。 */
    if (XWidget_autoFillBackground(self)) {
        XPalette pal = XWidget_palette(self);
        XPaletteColorRole role = XWidget_backgroundRole(self);
        XColor c;
        XRect r;
        if (role == XPaletteColorRole_NoRole)
            role = XPaletteColorRole_Window;
        c = XPalette_color(&pal, XPaletteColorGroup_Active, role);
        XRect_init(&r, 0, 0, XWidget_width(self), XWidget_height(self));
        XPainter_fillRect(&painter, &r, XColor_rgba(&c));
    }
    XLabel_drawContents((XLabel*)self, &painter);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
#endif /* XPALETTE_ON && XWINDOWEVENT_ON */
}

/** @brief 鼠标按下：可选中时开始拖选；命中链接时优先记录链接按下索引。 */
static void VXLabel_mousePressEvent(XWidget* self, XEvent* event)
{
    XLabel* label = (XLabel*)self;
    XMouseEvent* me;
    int link, pos, byte;
    if (!self || !event) return;
    if (XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS) return;
    me = (XMouseEvent*)event;
    label->m_pressedLink = -1;
    /* 按下锚点记录归控制器：每次按下先复位（对标 m_anchorOnMousePress
       的按下刷新语义）。 */
    if (label->m_textControl &&
        label->m_textControl->m_anchorOnMousePress) {
        XFree_System(label->m_textControl->m_anchorOnMousePress);
        label->m_textControl->m_anchorOnMousePress = NULL;
    }
    if (label->m_isTextLabel &&
        (label->m_textInteractionFlags &
         XLabelTextInteraction_LinksAccessibleByMouse) &&
        label->m_linkCount > 0) {
        link = label_hitLinkAt(label, &me->m_position);
        if (link >= 0) {
            label->m_pressedLink = link;
            label->m_textSelecting = false;
            XEvent_accept(event);
            return;
        }
    }
    if (XMouseEvent_button(me) == XMouseButton_LeftButton &&
        label->m_isTextLabel &&
        (label->m_textInteractionFlags &
         XLabelTextInteraction_TextSelectableByMouse)) {
        /* 拖选状态机归控制器：按下点写入光标与选区锚点（塌陷旧选区，
           对标 setCursorPosition(pos, MoveAnchor)）。 */
        pos = label_posToUtf16(label, &me->m_position);
        byte = label_utf16ToByte(label, pos);
        label_setCursorSelection(label, byte, byte);
        label->m_textSelecting = true;
        XWidget_setFocus((XWidget*)label);
        XWidget_update((XWidget*)label);
        XEvent_accept(event);
        return;
    }
    label->m_textSelecting = false;
    XEvent_ignore(event);
}

/** @brief 鼠标释放：按下与释放命中同一链接时交 label_activateLink
 *         （外链开关为真则外开、不发 linkActivated；否则发 linkActivated）。 */
static void VXLabel_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XLabel* label = (XLabel*)self;
    XMouseEvent* me;
    int link, pressed, pos;
    if (!self || !event) return;
    if (XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_RELEASE) return;
    me = (XMouseEvent*)event;
    if (label->m_textSelecting &&
        (label->m_textInteractionFlags &
         XLabelTextInteraction_TextSelectableByMouse)) {
        pos = label_posToUtf16(label, &me->m_position);
        label_selectFromAnchor(label, pos);
        label->m_textSelecting = false;
        XEvent_accept(event);
        return;
    }
    pressed = label->m_pressedLink;
    label->m_pressedLink = -1;
    if (pressed >= 0 &&
        (label->m_textInteractionFlags &
         XLabelTextInteraction_LinksAccessibleByMouse)) {
        link = label_hitLinkAt(label, &me->m_position);
        if (link == pressed && link >= 0 && link < label->m_linkCount) {
            label_activateLink(label, label->m_links[link].m_href);
            XEvent_accept(event);
            return;
        }
    }
    XEvent_ignore(event);
}

/** @brief 鼠标移动：拖选时扩展选择；否则链接悬停交控制器并转发信号。 */
static void VXLabel_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XLabel* label = (XLabel*)self;
    XMouseEvent* me;
    int pos;
    if (!self || !event) return;
    if (XEvent_type(event) != XEVENT_TYPE_MOUSE_MOVE) return;
    me = (XMouseEvent*)event;
    if (label->m_textSelecting &&
        (label->m_textInteractionFlags &
         XLabelTextInteraction_TextSelectableByMouse)) {
        pos = label_posToUtf16(label, &me->m_position);
        label_selectFromAnchor(label, pos);
        XEvent_accept(event);
        return;
    }
    if (!label->m_isTextLabel ||
        !(label->m_textInteractionFlags &
          XLabelTextInteraction_LinksAccessibleByMouse) ||
        label->m_linkCount <= 0 ||
        !label->m_textControl) {
        XEvent_ignore(event);
        return;
    }
    /* 悬停链接命中与 linkHovered 发射归控制器（按 href 去重，对标
       QWidgetTextControl::mouseMoveEvent 的锚点路径）；壳经转发槽驱动
       公开信号与手型光标。事件坐标先经适配层换算（壳布局反查 px→字节，
       再合成为控制器行盒坐标），保证控制器命中与标签布局一致。拖选
       进行中的 move 不在此路由（保持现行「拖选期不发悬停」语义）。 */
    {
        XMouseEvent synth = *me;
        XPoint p;
        int byte = label_utf16ToByte(
            label, label_posToUtf16(label, &me->m_position));
        if (label_byteToControlPoint(label, byte, &p)) {
            synth.m_position = p;
            XTextControl_processEvent(label->m_textControl,
                                      (XEvent*)&synth);
        }
    }
    XEvent_accept(event);
}

/** @brief 鼠标双击：可选文本时选中当前词，否则交由父类处理。 */
static void VXLabel_mouseDoubleClickEvent(XWidget* self, XEvent* event)
{
    XLabel* label = (XLabel*)self;
    XMouseEvent* me;
    int pos;
    if (!self || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK)
        return;
    me = (XMouseEvent*)event;
    if (XMouseEvent_button(me) == XMouseButton_LeftButton &&
        label->m_isTextLabel &&
        (label->m_textInteractionFlags &
         XLabelTextInteraction_TextSelectableByMouse)) {
        pos = label_posToUtf16(label, &me->m_position);
        label_selectWordAt(label, pos);
        XWidget_setFocus((XWidget*)label);
        XEvent_accept(event);
        return;
    }
    XClass_Parent(XFrame, EXWidget_MouseDoubleClickEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/**
 * @brief      光标处链接激活（键盘回车路径，增量：LinksAccessibleByKeyboard）。
 * @details    对标控制器回车分支：有选区即消费事件；选区与链接区间
 *             相交时交 label_activateLink 按外链开关处置（为真则平台外开、
 *             不再发信号；为假发 linkActivated；使用标签自有 href 保真，
 *             见 label_buildControlHtml 的 href 承载说明）。
 * @return     事件是否被消费（有选区即 true，对标控制器无条件 accept）。
 */
static bool label_activateLinkAtCursor(XLabel* label)
{
    int pos = 0;
    int anchor = 0;
    int start, end, li;
    if (!label || !label->m_textControl) return false;
    label_ctlCursor(label, &pos, &anchor);
    if (pos == anchor) return false; /* 无选区：不消费 */
    start = pos < anchor ? pos : anchor;
    end = pos < anchor ? anchor : pos;
    for (li = 0; li < label->m_linkCount; ++li) {
        if (start < label->m_links[li].m_end &&
            end > label->m_links[li].m_start) {
            label_activateLink(label, label->m_links[li].m_href);
            break;
        }
    }
    return true;
}

/** @brief 键盘选择/链接导航：方向键/Home/End 经控制器 moveCursor 分派，
 *         Shift 经 KeepAnchor 扩展，Ctrl+A 全选，Ctrl+C 选中复制（增量），
 *         回车激活链接与 Tab 循环聚焦锚点为键盘链接导航增量。
 *  @note  键盘链接导航仅要求 LinksAccessibleByKeyboard（对标 Qt
 *         QLabel::focusNextPrevChild 桥的启用条件，不依赖
 *         TextSelectableByKeyboard）；方向键/全选/复制仍要求
 *         TextSelectableByKeyboard（现行门禁不变）。 */
static void VXLabel_keyPressEvent(XWidget* self, XEvent* event)
{
    XLabel* label = (XLabel*)self;
    XKeyEvent* ke;
    int key, mode;
    bool shift, control, handled, keyLinkNav;
    int flags;
    if (!self || !event) return;
    if (XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) return;
    ke = (XKeyEvent*)event;
    key = XKeyEvent_key(ke);
    flags = (int)label->m_textInteractionFlags;
    keyLinkNav = (flags & (int)XLabelTextInteraction_LinksAccessibleByKeyboard) &&
                 (key == XKey_Tab || key == XKey_Backtab ||
                  key == XKey_Return || key == XKey_Enter);
    if (!label->m_isTextLabel ||
        (!(label->m_textInteractionFlags &
           XLabelTextInteraction_TextSelectableByKeyboard) &&
         !keyLinkNav) ||
        !label->m_textControl) {
        XEvent_ignore(event);
        return;
    }
    shift = (XKeyEvent_modifiers(ke) &
             XKeyboardModifier_ShiftModifier) != 0;
    control = (XKeyEvent_modifiers(ke) &
               XKeyboardModifier_ControlModifier) != 0;
    mode = shift ? (int)XTextControlMoveMode_KeepAnchor
                 : (int)XTextControlMoveMode_MoveAnchor;
    handled = true;
    if (control && !shift && (key == 'A' || key == 'a')) {
        /* 全选：锚点=文档首、光标=文档尾（控制器 selectAll 承载）。 */
        XTextControl_selectAll(label->m_textControl);
    } else if (control && !shift && (key == 'C' || key == 'c')) {
        /* 增量：选中复制（TextSelectableBy* 下 Ctrl+C 走控制器 copy）。 */
        XTextControl_copy(label->m_textControl);
    } else if (key == XKey_Left) {
        XTextControl_moveCursor(label->m_textControl,
                                (int)XTextControlMove_Left, mode);
    } else if (key == XKey_Right) {
        XTextControl_moveCursor(label->m_textControl,
                                (int)XTextControlMove_Right, mode);
    } else if (key == XKey_Home) {
        /* 现行语义：Home/End 定位文档首/尾（对标 Start/End 操作）。 */
        XTextControl_moveCursor(label->m_textControl,
                                (int)XTextControlMove_Start, mode);
    } else if (key == XKey_End) {
        XTextControl_moveCursor(label->m_textControl,
                                (int)XTextControlMove_End, mode);
    } else if ((key == XKey_Return || key == XKey_Enter) &&
               (flags & (int)XLabelTextInteraction_LinksAccessibleByKeyboard)) {
        /* 增量：键盘链接激活（回车，对标 LinksAccessibleByKeyboard）。 */
        handled = label_activateLinkAtCursor(label);
    } else if ((key == XKey_Tab || key == XKey_Backtab) &&
               (flags & (int)XLabelTextInteraction_LinksAccessibleByKeyboard)) {
        /* 增量：Tab/Shift+Tab 循环聚焦下/上一个锚点（控制器导航）。 */
        handled = XTextControl_setFocusToNextOrPreviousAnchor(
            label->m_textControl, key != XKey_Backtab);
    } else if (!(flags & (int)XLabelTextInteraction_TextEditable)) {
        handled = false;
    } else {
        /* 增量：TextEditable 路径——未消费按键交控制器编辑分派
           （插入/退格/删除/撤销等），再把控制器文档拉回壳的显示文本
           （对标 Qt：编辑落在 control 的文档上，绘制随 control 变）。 */
        XTextControl_processEvent(label->m_textControl, event);
        label_pullEditedText(label);
        handled = XEvent_isAccepted(event);
    }
    if (!handled) {
        XEvent_ignore(event);
        return;
    }
    label->m_textSelecting = false;
    XWidget_update((XWidget*)label);
    XEvent_accept(event);
}

/** @brief 焦点进入：焦点态同步控制器后交父类默认处理。 */
static void VXLabel_focusInEvent(XWidget* self, XEvent* event)
{
    XLabel* label = (XLabel*)self;
    XFocusReason reason = XFocusReason_Other;
    if (!self || !event) return;
#if XWINDOWEVENT_ON
    if (XFocusEvent_gotFocus((const XFocusEvent*)event))
        reason = XFocusEvent_reason((const XFocusEvent*)event);
#endif /* XWINDOWEVENT_ON */
    if (label && label->m_textControl)
        XTextControl_setFocus(label->m_textControl, true, reason);
    XClass_Parent(XFrame, EXWidget_FocusInEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 焦点离开：按 Qt 焦点原因清除文本选区（写回控制器）后交父类。 */
static void VXLabel_focusOutEvent(XWidget* self, XEvent* event)
{
    XLabel* label = (XLabel*)self;
    XFocusReason reason = XFocusReason_Other;
    bool keepSelection = false;
    if (!self || !event) return;
#if XWINDOWEVENT_ON
    if (XFocusEvent_lostFocus((const XFocusEvent*)event))
        reason = XFocusEvent_reason((const XFocusEvent*)event);
#endif /* XWINDOWEVENT_ON */
    /* QLabelPrivate::focusOutEvent 保留活动窗口/弹出窗口切换时的选区，
       其他失焦原因清除 QTextControl 选区；迁移后判定读控制器光标、
       清除写回控制器（塌陷 anchor/position 对）。 */
    keepSelection = reason == XFocusReason_ActiveWindow ||
                    reason == XFocusReason_Popup;
    if (label && !keepSelection) {
        if (label_hasSelection(label)) {
            label_collapseSelection(label);
            XWidget_update((XWidget*)label);
        }
        label->m_textSelecting = false;
    }
    if (label && label->m_textControl)
        XTextControl_setFocus(label->m_textControl, false, reason);
    XClass_Parent(XFrame, EXWidget_FocusOutEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

#if XMENU_ON
/** @brief 右键菜单事件：可交互文本标签弹出控制器标准菜单（增量能力）。
 *  @details 对标 QLabel 可交互时经 control->createStandardContextMenu
 *           弹出（复制/全选，可编辑时含撤销/剪切/粘贴/删除）；菜单的
 *           popup 与 DeleteOnClose 生命周期留在壳（与 XLineEdit 同构）；
 *           动作灰化条件读取控制器状态。不可交互时交父类默认处理。 */
static void VXLabel_contextMenuEvent(XWidget* self, XEvent* event)
{
    XLabel* label = (XLabel*)self;
    XContextMenuEvent* ctx;
    XMenu* menu;
    XPoint global;
    if (!label || !event ||
        XEvent_type(event) != XEVENT_TYPE_CONTEXT_MENU) return;
    if (!label->m_isTextLabel || !label->m_textControl ||
        (label->m_textInteractionFlags &
         (XLabelTextInteraction_TextSelectableByMouse |
          XLabelTextInteraction_TextSelectableByKeyboard |
          XLabelTextInteraction_TextEditable)) == 0u)
        return; /* 不可交互：保持现行无菜单行为 */
    menu = XTextControl_createStandardContextMenu(label->m_textControl);
    if (!menu) return;
    ctx = (XContextMenuEvent*)event;
    global = XContextMenuEvent_globalPosition(ctx);
    /* 对标 Qt：popup 非阻塞；关闭后由 DeleteOnClose 属性自删。 */
    XWidget_setAttribute((XWidget*)menu, XWidgetAttribute_DeleteOnClose,
                         true);
    XMenu_popup(menu, &global);
    XEvent_accept(event);
}
#endif /* XMENU_ON */

/** @brief 输入法事件：TextEditable 路径交控制器提交，提交结果回写显示文本。
 *  @details 控制器承载 preedit 生命周期与提交插入；提交后把控制器纯文本
 *           拉回壳的显示文本（控制器→壳，见 label_pullEditedText），
 *           使标签显示随编辑刷新（对标 Qt：绘制由 control 承载文档）。
 *           非可编辑标签保持现行忽略行为。 */
static void VXLabel_inputMethodEvent(XWidget* self, XEvent* event)
{
    XLabel* label = (XLabel*)self;
    if (!label || !event ||
        XEvent_type(event) != XEVENT_TYPE_INPUT_METHOD) return;
    if (!label->m_textControl ||
        !(label->m_textInteractionFlags &
          XLabelTextInteraction_TextEditable))
        return;
    XTextControl_processEvent(label->m_textControl, event);
    label_pullEditedText(label);
    XEvent_accept(event);
}

/** @brief 深拷贝：父类拷贝后深拷文本/绘图记录/链接，像素图共享。 */
static void VXLabel_copy(XLabel* self, const XLabel* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XLabel_init(self, NULL, 0);
    XClass_Parent(XFrame, EXClass_Copy,
                  void(*)(XFrame*, const XFrame*))((XFrame*)self,
                                                   (const XFrame*)other);
    /* 释放目标已有的标签级资源 */
    if (self->m_text) { XClassDelete((XClass*)self->m_text); self->m_text = NULL; }
    if (self->m_displayText) { XClassDelete((XClass*)self->m_displayText); self->m_displayText = NULL; }
    label_freeLinks(self);
    label_freeImageRuns(self);
    if (self->m_picture) {
        XClassDelete(self->m_picture);
        self->m_picture = NULL;
    }
    XPixmap_init(&self->m_pixmap);
    /* 深拷贝标签字段 */
    self->m_text = XString_create_copy(other->m_text);
    self->m_displayText = XString_create_copy(other->m_displayText);
    self->m_textFormat = other->m_textFormat;
    self->m_effectiveTextFormat = other->m_effectiveTextFormat;
    self->m_alignment = other->m_alignment;
    self->m_isTextLabel = other->m_isTextLabel;
    self->m_wordWrap = other->m_wordWrap;
    self->m_scaledContents = other->m_scaledContents;
    self->m_openExternalLinks = other->m_openExternalLinks;
    self->m_indent = other->m_indent;
    self->m_margin = other->m_margin;
    self->m_textInteractionFlags = other->m_textInteractionFlags;
    self->m_pressedLink = -1;
    self->m_textSelecting = false;
#if XTEXTDOCUMENT_ON
    /* 资源提供者（借用）随拷贝转移：必须在下方 label_rebuildDisplay
       之前就位，否则重建时解析图片拿不到提供者的资源。
       [复核修正 2026-11-18] 且必须**透传给副本自己的文档**——副本持有
       独立的 XTextControl/文档（label_resolveImageResource 只读文档的
       m_resourceProvider，标签自存字段从不参与解析），只复制标签字段
       会让副本的富文本图片解析断链（getter 却返回提供者，自相矛盾）。
       对标 Qt qlabel.cpp:1533-1534（控件建好时把 provider 透传给它的
       文档）。 */
    self->m_resourceProvider = other->m_resourceProvider;
    self->m_resourceProviderUserData = other->m_resourceProviderUserData;
    label_forwardResourceProvider(self);
#endif /* XTEXTDOCUMENT_ON */
    if (other->m_picture)
        self->m_picture = XPicture_create_copy(other->m_picture,
                                               XCLASS_DEFAULT_MEMORY_TYPE);
    XClassCopy(&self->m_pixmap, &other->m_pixmap);
    self->m_movie = other->m_movie;
    /* buddy 为借用指针 + destroyed 自摘连接：先断开目标既有 buddy 的
       连接再覆盖（同 setBuddy 换绑口径）。 */
    if (self->m_buddy)
        XObject_disconnect((XObject*)self->m_buddy,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)self, label_buddyDestroyedSlot);
    self->m_buddy = other->m_buddy;
    if (self->m_buddy)
        XObject_connect((XObject*)self->m_buddy,
                          XSignal(XObject_destroyed_signal),
                          (XObject*)self, label_buddyDestroyedSlot,
                          XConnectionType_Direct);
    /* 显示文本/链接表/助记符按拷贝后的原始文本重建（源显示文本可能已
       按源伙伴做过 '&' 改写；重建保证目标与"目标伙伴"一致），随后把源
       光标镜像进控制器（定时器/焦点态不拷，对标迁移审计 5.4-3 约定）。 */
    label_rebuildDisplay(self);
    if (self->m_textControl) {
        int pos = 0;
        int anchor = 0;
        XTextControl_setTextInteractionFlags(
            self->m_textControl, (int)self->m_textInteractionFlags);
        if (other->m_textControl)
            XTextControl_textCursor(other->m_textControl, &pos, &anchor);
        XTextControl_setTextCursor(self->m_textControl, pos, anchor, false);
    }
}

/** @brief 移动语义：父类移动后转移资源所有权，源对象归默认值。 */
static void VXLabel_move(XLabel* self, XLabel* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XLabel_init(self, NULL, 0);
    XClass_Parent(XFrame, EXClass_Move,
                  void(*)(XFrame*, XFrame*))((XFrame*)self, (XFrame*)other);
    /* 释放目标已有标签级资源 */
    if (self->m_text) { XClassDelete((XClass*)self->m_text); self->m_text = NULL; }
    if (self->m_displayText) { XClassDelete((XClass*)self->m_displayText); self->m_displayText = NULL; }
    label_freeLinks(self);
    label_freeImageRuns(self);
    if (self->m_picture) {
        XClassDelete(self->m_picture);
        self->m_picture = NULL;
    }
    /* 转移资源 */
    self->m_text = other->m_text; other->m_text = XString_create();
    self->m_displayText = other->m_displayText; other->m_displayText = XString_create();
    self->m_textFormat = other->m_textFormat;
    self->m_effectiveTextFormat = other->m_effectiveTextFormat;
    self->m_alignment = other->m_alignment;
    self->m_isTextLabel = other->m_isTextLabel;
    self->m_wordWrap = other->m_wordWrap;
    self->m_scaledContents = other->m_scaledContents;
    self->m_openExternalLinks = other->m_openExternalLinks;
    self->m_indent = other->m_indent;
    self->m_margin = other->m_margin;
    self->m_textInteractionFlags = other->m_textInteractionFlags;
    self->m_pressedLink = other->m_pressedLink;
    self->m_textSelecting = other->m_textSelecting;
    self->m_picture = other->m_picture; other->m_picture = NULL;
    XClassMove(&self->m_pixmap, &other->m_pixmap);
    XPixmap_init(&other->m_pixmap); /* 源像素图保留有效 vtable，可安全析构 */
    self->m_movie = other->m_movie; other->m_movie = NULL;
    /* 助记符绑定不可跨对象转移（信号接收者/全局注册表都锚定源对象）：
       源绑定先释放，目标既有绑定也先释放，转移后按新文本重建。 */
    label_detachBuddyShortcut(other);
    label_detachBuddyShortcut(self);
    self->m_buddy = other->m_buddy; other->m_buddy = NULL;
    /* buddy 的 destroyed 连接登记的接收者仍是源对象地址：按旧接收者
       断开再以新对象重接（同下方控制器转发的接收者变更口径）。 */
    if (self->m_buddy) {
        XObject_disconnect((XObject*)self->m_buddy,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)other, label_buddyDestroyedSlot);
        XObject_connect((XObject*)self->m_buddy,
                          XSignal(XObject_destroyed_signal),
                          (XObject*)self, label_buddyDestroyedSlot,
                          XConnectionType_Direct);
    }
    self->m_links = other->m_links; other->m_links = NULL;
    self->m_linkCount = other->m_linkCount; other->m_linkCount = 0;
    self->m_linkCapacity = other->m_linkCapacity; other->m_linkCapacity = 0;
#if XTEXTDOCUMENT_ON
    /* 资源提供者（借用）随移动转移（源置空，避免悬垂回调）。控制器与其
       文档一并转移到目标 ⇒ 文档侧 provider 随控制器同源转移；仍显式
       补一次透传，保证「目标文档 = 转移过来的控制器」时 provider 与
       标签自存字段一致（对标 qlabel.cpp:1363-1369 / :1533-1534）。 */
    self->m_resourceProvider = other->m_resourceProvider;
    other->m_resourceProvider = NULL;
    self->m_resourceProviderUserData = other->m_resourceProviderUserData;
    other->m_resourceProviderUserData = NULL;
#endif /* XTEXTDOCUMENT_ON */
    /* 图片运行不整表转移：下方 label_rebuildDisplay 会按转移后的文本
       重新解析并重建（源表在此释放，避免所有权悬空）。 */
    label_freeImageRuns(other);
    /* 控制器所有权转移；接收者地址变更，重接控制器信号转发。目标已持有
       控制器时（对已初始化对象 move 赋值）先断开其转发连接并释放，与
       上方文本/链接/绘图记录的“先释放再覆盖”口径一致。 */
    if (self->m_textControl) {
        XObject_disconnect((XObject*)self->m_textControl,
                             LABEL_LINKHOVERED_SIGNAL_ID,
                             (XObject*)self, label_linkHoveredForward);
        XClassDelete(self->m_textControl);
        self->m_textControl = NULL;
    }
    self->m_textControl = other->m_textControl; other->m_textControl = NULL;
    if (self->m_textControl) {
        /* 连接登记的接收者仍是源对象地址，先按旧接收者断开再重接。 */
        XObject_disconnect((XObject*)self->m_textControl,
                             LABEL_LINKHOVERED_SIGNAL_ID,
                             (XObject*)other, label_linkHoveredForward);
        label_connectTextControl(self);
    }
#if XTEXTDOCUMENT_ON
    /* 控制器转移完成后补透传：保证「转移过来的控制器文档」与标签自存的
       provider 一致（解析链只认文档侧 provider）。 */
    label_forwardResourceProvider(self);
#endif /* XTEXTDOCUMENT_ON */
    /* 显示文本/链接/助记符按"转移后的文本 + 目标伙伴"重建（控制器文档
       随之同步；光标由 label_syncTextControl 捕获后钳位恢复）。 */
    label_rebuildDisplay(self);
    /* 源对象归构造默认值 */
    other->m_isTextLabel = false;
    other->m_pressedLink = -1;
    other->m_textSelecting = false;
    other->m_hasShortcut = false;
    other->m_mnemonicStart = -1;
    other->m_mnemonicLen = 0;
}

/** @brief 析构：释放文本/显示文本/链接/绘图记录/像素图/控制器后交父类。 */
static void VXLabel_deinit(XLabel* self)
{
    if (!self) return;
    label_clearContents(self); /* 内含助记符快捷键释放 */
    label_detachBuddyShortcut(self); /* 幂等兜底：未清内容路径也保证注销 */
    if (self->m_text) { XClassDelete((XClass*)self->m_text); self->m_text = NULL; }
    if (self->m_displayText) { XClassDelete((XClass*)self->m_displayText); self->m_displayText = NULL; }
    label_freeImageRuns(self);
#if XTEXTDOCUMENT_ON
    /* 资源提供者是借用回调：析构只清指针，不碰外部对象。 */
    self->m_resourceProvider = NULL;
    self->m_resourceProviderUserData = NULL;
#endif /* XTEXTDOCUMENT_ON */
    if (self->m_textControl) {
        XClassDelete(self->m_textControl);
        self->m_textControl = NULL;
    }
    /* 断开 buddy destroyed 自摘连接（接收者=self 即将失效；显式断开同
       控制器转发口径，随后基类析构亦会清理接收者侧登记）。 */
    if (self->m_buddy) {
        XObject_disconnect((XObject*)self->m_buddy,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)self, label_buddyDestroyedSlot);
        self->m_buddy = NULL;
    }
    /* [悬垂加固 2026-10-25] 析构即注销控件级 hfw handler：防布局在
     * 控件释放后激活时经 handler 调入已释放内存（三路审计·尺寸维度
     * F5c）。 */
    XWidget_setHeightForWidthHandler((XWidget*)self, NULL, NULL);
    XClass_Deinit_Parent(XFrame, (XFrame*)self);
}

/* ==================== 刷新（对标 QLabelPrivate::updateLabel） ==================== */

/** @brief 控件级 heightForWidth 回调：把换行感知的按宽求高接入
 *  XWidget_heightForWidth 的 handler 链。
 * @details 布局条目（XWidgetItem）查高度走**控件级** API，不经
 *   XLabel_heightForWidth 公开入口；XLabel 未注册 handler 时该链路
 *   回落静态 sizeHint 缓存（恒 0）——盒布局把换行标签当 0 高分配，
 *   后续条目叠印其上（真机窗口设置页说明行/状态行叠字实证
 *   2026-10-25，桌面 400x800 复现）。 */
static int label_heightForWidthHandler(XWidget* widget, int width,
                                       void* userData)
{
    (void)userData;
    if (!widget) return -1;
    return label_sizeForWidth((const XLabel*)widget, width).height;
}

/** @brief 刷新 sizeHint 失效、heightForWidth 与重绘（对标 updateLabel）。 */
static void label_updateLabel(XLabel* self)
{
    XWidgetSizePolicy policy;
    bool wrap;
    if (!self) return;
    policy = XWidget_sizePolicy((XWidget*)self);
    wrap = self->m_wordWrap != false;
    if (XWidgetSizePolicy_hasHeightForWidth(&policy) != wrap) {
        XWidgetSizePolicy_setHeightForWidth(&policy, wrap);
        XWidget_setSizePolicyFull((XWidget*)self, &policy);
    }
    /* 控件级 hfw 接入随内容形态同步注册/注销：文本标签（Qt
     * QLabel::heightForWidth 对一切文本标签无条件应答，qlabel.cpp:611）
     * 才注册；策略位仍只随 wrap 翻转（Qt 同款：qlabel.cpp:1088-1089，
     * 策略位管布局是否使用 hfw，handler 管应答值，两个事实源解耦）。 */
    if (self->m_isTextLabel) {
        if (((XWidget*)self)->m_heightForWidthHandler !=
            label_heightForWidthHandler)
            XWidget_setHeightForWidthHandler((XWidget*)self,
                                             label_heightForWidthHandler,
                                             NULL);
    } else if (((XWidget*)self)->m_heightForWidthHandler ==
               label_heightForWidthHandler) {
        XWidget_setHeightForWidthHandler((XWidget*)self, NULL, NULL);
    }
    /* [Qt 对齐 qlabel.cpp:781-816] 推送 sizeHint/minimumSizeHint：
     * XWidget 尺寸查询走静态缓存（无虚分派），XLabel 此前从不推送 →
     * 布局对任意标签的首选/最小尺寸恒为 0（真机说明行/状态行叠字根因
     * 之一，也是各页面普遍手工 setFixedHeight 的根因）。Qt 为查询时懒
     * 重算，本框架为推送式缓存——内容变化时在此推新值即等价。
     * minimumSizeHint 按 Qt 公式：宽=sizeForWidth(0)、高=sizeForWidth
     * (MAX)（一行高），且 sizeHint 高更小时收敛到它。 */
    {
        XSize sh = label_sizeForWidth(self, -1);
        XSize msh;
        msh.width = label_sizeForWidth(self, 0).width;
        msh.height = label_sizeForWidth(self, XWIDGET_MAX_SIZE).height;
        if (sh.height < msh.height) msh.height = sh.height;
        XWidget_setSizeHint((XWidget*)self, &sh);
        XWidget_setMinimumSizeHint((XWidget*)self, &msh);
    }
    XWidget_updateGeometry((XWidget*)self);
    XWidget_update((XWidget*)self);
}

/** @brief 按 Qt 规则更新鼠标跟踪（富文本时开启，切回纯文本不关闭）。 */
static void label_updateMouseTracking(XLabel* self)
{
    if (!self) return;
    /* QLabel::setText() 只在生效格式为富文本时调用 setMouseTracking(true)。
       Qt 明确保留从富文本切回纯文本后的跟踪状态，因此这里不能把它
       依据交互标志重新计算后关闭，也不能因默认 LinksAccessibleByMouse
       而额外打开。 */
    if (self->m_effectiveTextFormat != XLabelTextFormat_PlainText)
        XWidget_setMouseTracking((XWidget*)self, true);
}

/* ==================== 生命周期（对标 QLabel 构造/析构） ==================== */

/* SizeHint 族虚槽（`VX*` 槽体；按《api命名风格》*_base 契约：业务逻辑
 * 只放 `VX*` 槽体，对外唯一入口是分派 `XWidget_sizeHint_base` /
 * `XWidget_minimumSizeHint_base`——VXLabel_sizeHint /
 * VXLabel_minimumSizeHint 业务定义在本文件尾部，此处前置声明）。 */
static XSize VXLabel_sizeHint(const XWidget* self);
static XSize VXLabel_minimumSizeHint(const XWidget* self);

XVtable* XLabel_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XLabel)
    XVTABLE_INHERIT_XCLASS(XFrame);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_SizeHint, VXLabel_sizeHint);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MinimumSizeHint,
                             VXLabel_minimumSizeHint);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_Event, VXLabel_event);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VXLabel_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ChangeEvent, VXLabel_changeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent, VXLabel_keyPressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent, VXLabel_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent,
                             VXLabel_mouseReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent, VXLabel_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseDoubleClickEvent,
                             VXLabel_mouseDoubleClickEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_FocusInEvent, VXLabel_focusInEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_FocusOutEvent, VXLabel_focusOutEvent);
#if XMENU_ON
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ContextMenuEvent,
                             VXLabel_contextMenuEvent);
#endif /* XMENU_ON */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_InputMethodEvent,
                             VXLabel_inputMethodEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXLabel_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXLabel_move);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXLabel_deinit);
    return XVTABLE_DEFAULT;
}

void XLabel_init(XLabel* self, XWidget* parent, XWidgetFlags flags)
{
    XWidgetSizePolicy policy;
    if (!self) return;
    XMemset(self, 0, sizeof(XLabel));
    XFrame_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XLabel);
    self->m_text = XString_create();
    self->m_displayText = XString_create();
    self->m_textFormat = XLabelTextFormat_AutoText;
    self->m_effectiveTextFormat = XLabelTextFormat_PlainText;
    self->m_alignment = XAlignment_Left | XAlignment_VCenter;
    self->m_isTextLabel = false;
    self->m_wordWrap = false;
    self->m_scaledContents = false;
    self->m_openExternalLinks = false;
    self->m_indent = -1;
    self->m_margin = 0;
    self->m_textInteractionFlags =
        XLabelTextInteraction_LinksAccessibleByMouse;
    self->m_pressedLink = -1;
    self->m_textSelecting = false;
    self->m_hasShortcut = false;
    self->m_mnemonicStart = -1;
    self->m_mnemonicLen = 0;
    self->m_buddyShortcut = NULL;
    XPixmap_init(&self->m_pixmap);
    /* 控制器宿主（对标 Qt QLabel 可交互时内持 QWidgetTextControl）：
       默认交互标志与标签一致（仅 LinksAccessibleByMouse）。 */
    self->m_textControl = XTextControl_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (self->m_textControl) {
        label_detachControlFont(self->m_textControl);
        XTextControl_setTextInteractionFlags(
            self->m_textControl,
            (int)XLabelTextInteraction_LinksAccessibleByMouse);
        label_connectTextControl(self);
    }
    policy = XWidgetSizePolicy_create_ex(XWidgetSizePolicy_Preferred,
                                         XWidgetSizePolicy_Preferred,
                                         XWidgetSizePolicyControl_Label);
    XWidget_setSizePolicyFull((XWidget*)self, &policy);
    XWidget_setForegroundRole((XWidget*)self, XPaletteColorRole_WindowText);
}

XLabel* XLabel_create_ex(XMemoryType memory, XWidget* parent,
                         XWidgetFlags flags)
{
    XLabel* self = (XLabel*)XMemory_malloc(sizeof(XLabel), memory);
    if (!self) return NULL;
    XMemset(self, 0, sizeof(XLabel));
    XLabel_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

void XLabel_init_2(XLabel* self, const char* utf8, XWidget* parent,
                   XWidgetFlags flags)
{
    if (!self) return;
    XLabel_init(self, parent, flags);
    XLabel_setText_2(self, utf8);
}

XLabel* XLabel_create_2_ex(XMemoryType memory, const char* utf8,
                           XWidget* parent, XWidgetFlags flags)
{
    XLabel* self = (XLabel*)XMemory_malloc(sizeof(XLabel), memory);
    if (!self) return NULL;
    XMemset(self, 0, sizeof(XLabel));
    XLabel_init_2(self, utf8, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 文本（对标 QLabel text/setText/setNum） ==================== */

const XString* XLabel_text(const XLabel* self)
{
    if (!self) return NULL;
    return self->m_text; /* init/clearContents 后恒为非空空串 */
}

void XLabel_setText(XLabel* self, const XString* text)
{
    XString* copy;
    const char* t;
    if (!self) return;
    /* 同值早退按**生效文本**比较（qlabel.cpp:231-232 的
       `if (d->text == text) return;`）：NULL 与空串同义（头注契约
       「NULL 视为空」），所以 setText(NULL) 与 setText("") 必须同参
       同果——此前早退只认「入参非 NULL」，像素图标签上 setText_2("")
       早退保图、setText(NULL) 却走清内容分支（清像素图并切成空文本
       标签），与 Qt 的 QString()/QString("") 同义性不符。 */
    if (self->m_text) {
        if (text) {
            if (XString_equals(self->m_text, text, XChar_CaseSensitive))
                return;
        } else if (XString_isEmpty_base((const XContainer*)self->m_text)) {
            return;
        }
    }
    copy = text ? XString_create_copy(text) : XString_create();
    if (!copy) return;
    label_clearContents(self);
    XString_assign(self->m_text, copy);
    XClassDelete((XClass*)copy);
    self->m_isTextLabel = true;
    if (self->m_textFormat == XLabelTextFormat_AutoText) {
        t = XString_toUtf8(self->m_text);
        self->m_effectiveTextFormat = label_mightBeRichText(t)
            ? XLabelTextFormat_RichText : XLabelTextFormat_PlainText;
    } else {
        self->m_effectiveTextFormat = self->m_textFormat;
    }
    label_rebuildDisplay(self);
    label_updateMouseTracking(self);
    label_updateLabel(self);
}

void XLabel_setText_2(XLabel* self, const char* utf8)
{
    XString* s;
    if (!self) return;
    s = XString_create_utf8(utf8 ? utf8 : "");
    if (!s) return;
    XLabel_setText(self, s);
    XClassDelete((XClass*)s);
}

XLabelTextFormat XLabel_textFormat(const XLabel* self)
{
    return self ? self->m_textFormat : XLabelTextFormat_AutoText;
}

void XLabel_setTextFormat(XLabel* self, XLabelTextFormat format)
{
    const char* t;
    if (!self || self->m_textFormat == format) return;
    self->m_textFormat = format;
    if (self->m_isTextLabel) {
        if (format == XLabelTextFormat_AutoText) {
            t = XString_toUtf8(self->m_text);
            self->m_effectiveTextFormat = label_mightBeRichText(t)
                ? XLabelTextFormat_RichText : XLabelTextFormat_PlainText;
        } else {
            self->m_effectiveTextFormat = format;
        }
        label_rebuildDisplay(self);
        label_updateMouseTracking(self);
        label_updateLabel(self);
    }
}

void XLabel_setNum(XLabel* self, int num)
{
    XString* s;
    if (!self) return;
    s = XString_create();
    if (!s) return;
    XString_setNum_int(s, num, 10);
    XLabel_setText(self, s);
    XClassDelete((XClass*)s);
}

void XLabel_setNum_2(XLabel* self, double num)
{
    XString* s;
    if (!self) return;
    s = XString_create();
    if (!s) return;
    XString_setNum_double(s, num, 'g', 6);
    XLabel_setText(self, s);
    XClassDelete((XClass*)s);
}

void XLabel_clear(XLabel* self)
{
    if (!self) return;
    label_clearContents(self);
    label_updateLabel(self);
}

/* ===== 富文本资源提供者（对标 QLabel resourceProvider/setResourceProvider，
   qlabel.h:61-62） ===== */

#if XTEXTDOCUMENT_ON
void XLabel_setResourceProvider(XLabel* self,
                                XTDResourceProviderFunc provider,
                                void* userData)
{
    if (!self) return;
    /* ① 标签自存（对标 QLabelPrivate::resourceProvider）。 */
    self->m_resourceProvider = provider;
    self->m_resourceProviderUserData = userData;
    /* ② 透传内持文档（对标 qlabel.cpp:1363-1369 的
     *    `d->control->document()->setResourceProvider(provider)`）。 */
    label_forwardResourceProvider(self);
    /* ③ 已有富文本中的图片按新提供者重新解析（新提供者可能给出不同
     *    图像），并刷新尺寸提示/重绘。 */
    if (self->m_imageRunCount > 0) {
        label_resolveImages(self);
        label_updateLabel(self);
    }
}

XTDResourceProviderFunc XLabel_resourceProvider(const XLabel* self,
                                                void** outUserData)
{
    XTextDocument* doc;
    XTDResourceProviderFunc provider;
    void* userData = NULL;
    if (outUserData) *outUserData = NULL;
    if (!self) return NULL;
    /* 对标 Qt QLabel::resourceProvider（qlabel.cpp:1350-1354）：
     *   `return d->control ? d->control->document()->resourceProvider()
     *                       : d->resourceProvider;`
     * ⇒ **控件文档存在时以文档侧的 provider 为准**（文档才是真正参与
     * 资源解析的一方），控件文档缺失才回退标签自存值。
     * [复核修正 2026-11-18] 此前恒返回标签自存值（与 Qt 取反），且头
     * 注释自相矛盾，已按 Qt 原文改正。 */
    doc = self->m_textControl ? XTextControl_document(self->m_textControl)
                              : NULL;
    if (doc) {
        provider = XTextDocument_resourceProvider(doc, &userData);
        if (outUserData) *outUserData = userData;
        return provider;
    }
    if (outUserData) *outUserData = self->m_resourceProviderUserData;
    return self->m_resourceProvider;
}
#endif /* XTEXTDOCUMENT_ON */

/* ==================== 图像/绘图记录/影片（对标 QLabel） ==================== */

XPixmap XLabel_pixmap(const XLabel* self)
{
    XPixmap out;
    XMemset(&out, 0, sizeof(out)); /* 裸栈清零：防 init 的 vtable 探测把前序帧残留误判为已初始化而释放陈旧 m_data */
    XPixmap_init(&out);
    if (self)
        XClassCopy(&out, &self->m_pixmap);
    return out;
}

void XLabel_setPixmap(XLabel* self, const XPixmap* pixmap)
{
    if (!self) return;
    /* [空像素图守卫 2026-10-25] 对标 qlabel.cpp:307 首项 !d->pixmap：
       传入『非 NULL 指针但空数据』的像素图（加载失败场景）此前被
       NULL==NULL 相等判断误判为无操作，静默不生效（内容维度审计
       F5）。仅在双方都有共享数据且同源时才短路。 */
    if (pixmap && pixmap->m_data != NULL &&
        self->m_pixmap.m_data == pixmap->m_data)
        return; /* 同一共享数据：无操作 */
    label_clearContents(self);
    if (pixmap && !XPixmap_isNull(pixmap))
        XClassCopy(&self->m_pixmap, pixmap);
    label_updateLabel(self);
}

XPicture* XLabel_picture(const XLabel* self)
{
    return self ? self->m_picture : NULL;
}

void XLabel_setPicture(XLabel* self, const XPicture* picture)
{
    XPicture* copy;
    if (!self) return;
    label_clearContents(self);
    if (picture && !XPicture_isNull(picture)) {
        copy = XPicture_create_copy(picture, XCLASS_DEFAULT_MEMORY_TYPE);
        if (copy) self->m_picture = copy;
    }
    label_updateLabel(self);
}

XMovie* XLabel_movie(const XLabel* self)
{
    return self ? self->m_movie : NULL;
}

void XLabel_setMovie(XLabel* self, XMovie* movie)
{
    /* Qt QLabel::setMovie() always clears the previous contents, even when
       the same QMovie pointer is supplied again.  Keep that observable
       reset semantics; the movie itself remains borrowed by the label. */
    if (!self) return;
    label_clearContents(self);
    self->m_movie = movie;
    /* [movie 帧回调 2026-10-25] 对标 qlabel.cpp:1239-1243：连接
     * updated（每帧重绘）与 resized（帧尺寸变化失效提示重排）。此前
     * 从不连接 → 动画永久冻结（三路审计·内容维度 F2）。换影片/清除
     * 时由 label_clearContents 统一摘链。 */
    if (movie) {
        XObject_connect((XObject*)movie,
                          XSignal(XMovie_updated_signal),
                          (XObject*)self, label_movieUpdatedSlot,
                          XConnectionType_Direct);
        XObject_connect((XObject*)movie,
                          XSignal(XMovie_resized_signal),
                          (XObject*)self, label_movieResizedSlot,
                          XConnectionType_Direct);
        /* [2026-11-21 主线程 Qt 对齐] destroyed 自摘：Qt 以 QPointer<QMovie>
         * 持有影片（qlabel_p.h:94）⇒ 影片先销毁时 movie() 返 nullptr；本框架
         * 是裸借用指针，不接线则 movie() 返悬垂指针且 label_sizeForWidth
         * 会解引用它 ⇒ 用-after-free。按伙伴同款模式接线（label_movieDestroyedSlot）。 */
        XObject_connect((XObject*)movie,
                          XSignal(XObject_destroyed_signal),
                          (XObject*)self, label_movieDestroyedSlot,
                          XConnectionType_Direct);
    }
    label_updateLabel(self);
}

/* ==================== 布局属性（对标 QLabel） ==================== */

XAlignments XLabel_alignment(const XLabel* self)
{
    return self ? (self->m_alignment &
                   (XAlignment_VerticalMask | XAlignment_HorizontalMask))
                : (XAlignments)(XAlignment_Left | XAlignment_VCenter);
}

void XLabel_setAlignment(XLabel* self, XAlignments alignment)
{
    XAlignments masked;
    if (!self) return;
    masked = alignment & (XAlignment_VerticalMask | XAlignment_HorizontalMask);
    if (masked == (self->m_alignment &
                   (XAlignment_VerticalMask | XAlignment_HorizontalMask)))
        return;
    self->m_alignment =
        (self->m_alignment & ~(XAlignment_VerticalMask | XAlignment_HorizontalMask)) |
        masked;
    label_updateLabel(self);
}

bool XLabel_wordWrap(const XLabel* self)
{
    return self ? self->m_wordWrap : false;
}

void XLabel_setWordWrap(XLabel* self, bool on)
{
    if (!self || self->m_wordWrap == on) return;
    self->m_wordWrap = on;
    label_updateLabel(self);
}

int XLabel_indent(const XLabel* self)
{
    return self ? self->m_indent : -1;
}

void XLabel_setIndent(XLabel* self, int indent)
{
    if (!self || self->m_indent == indent) return;
    /* 存储为 int16：越界仅按存储范围钳位（Qt 的 int 语义在此区间内逐值
       一致）。任意负值都表示自动计算（Qt 同口径，indent() 原样回读），
       此前把 -5 归一成 -1 会让 indent() 与 Qt 不一致。 */
    if (indent < -32768) indent = -32768;
    if (indent > 32767) indent = 32767;
    self->m_indent = (int16_t)indent;
    label_updateLabel(self);
}

int XLabel_margin(const XLabel* self)
{
    return self ? self->m_margin : 0;
}

void XLabel_setMargin(XLabel* self, int margin)
{
    if (!self || self->m_margin == margin) return;
    /* Qt 允许负边距（内容区向外扩、尺寸提示收缩；qwidget 无钳位）。
       本实现按 int16 存储范围钳位，负值原样保留。 */
    if (margin < -32768) margin = -32768;
    if (margin > 32767) margin = 32767;
    self->m_margin = (int16_t)margin;
    label_updateLabel(self);
}

int XLabel_textPixelSize(const XLabel* self)
{
    return label_pixelSize(self);
}

void XLabel_setTextPixelSize(XLabel* self, int pixelHeight)
{
    XFont source;
    XFont font;
    if (!self) return;
    source = XWidget_font((XWidget*)self);
    if (pixelHeight <= 0) pixelHeight = label_bitmapInfo(self).m_height;
    /* 写入基类 XFont.pixelSize，再经 XWidget_setFont 统一刷新 */
    XFont_init(&font);
    XClassCopy(&font, &source);
    XClassDeinit(&source);
    XFont_setPixelSize(&font, pixelHeight);
    XWidget_setFont((XWidget*)self, &font);
    XClassDeinit(&font);
}

bool XLabel_hasScaledContents(const XLabel* self)
{
    return self ? self->m_scaledContents : false;
}

void XLabel_setScaledContents(XLabel* self, bool on)
{
    if (!self || self->m_scaledContents == on) return;
    self->m_scaledContents = on;
    XWidget_update((XWidget*)self);
}

/* ==================== 尺寸（对标 QLabel sizeHint/minimumSizeHint/heightForWidth） ==================== */

/** @brief SizeHint 虚槽体（注册虚表默认槽；对标 QLabel::sizeHint：按
 *         **当前文本**实时计算，不走缓存，文本时按 sizeForWidth(-1)）。
 *         按《api命名风格》*_base 契约：业务逻辑只放 `VX*` 槽体；对外
 *         唯一入口是分派 `XWidget_sizeHint_base`（头文件别名
 *         `XLabel_sizeHint_base`）。 */
static XSize VXLabel_sizeHint(const XWidget* self)
{
    const XLabel* label = (const XLabel*)self;
    XSize out;
    if (!label) { XSize_init(&out, 0, 0); return out; }
    return label_sizeForWidth(label, -1);
}

/** @brief MinimumSizeHint 虚槽体（注册虚表默认槽；对标
 *         QLabel::minimumSizeHint：非文本标签 == sizeHint；文本标签
 *         高为一行的尺寸、宽为宽度 0 时的最长不可断单元）。
 *         命名契约同 VXLabel_sizeHint。 */
static XSize VXLabel_minimumSizeHint(const XWidget* self)
{
    const XLabel* label = (const XLabel*)self;
    XSize out;
    XSize sh;
    if (!label) { XSize_init(&out, 0, 0); return out; }
    sh = label_sizeForWidth(label, -1);
    if (!label->m_isTextLabel)
        return sh;
    out.height = label_sizeForWidth(label, XWIDGET_MAX_SIZE).height;
    out.width = label_sizeForWidth(label, 0).width;
    if (sh.height < out.height) out.height = sh.height;
    return out;
}

int XLabel_heightForWidth(const XLabel* self, int width)
{
    if (!self) return -1;
    if (self->m_isTextLabel)
        return label_sizeForWidth(self, width).height;
    return XWidget_heightForWidth((XWidget*)self, width);
}

/* ==================== 伙伴与链接（对标 QLabel） ==================== */

XWidget* XLabel_buddy(const XLabel* self)
{
    return self ? self->m_buddy : NULL;
}

/** @brief 伙伴控件 destroyed 自摘槽（对标 QLabelPrivate::buddyDeleted，
 *         qlabel.cpp 接线 setBuddy 内 connect(buddy,&QObject::destroyed,
 *         …,QLabelPrivate::buddyDeleted)；Qt 以 QPointer<QWidget> 持有
 *         buddy（qlabel_p.h:103），销毁即自动置空——本框架以「destroyed
 *         发射帧上清借用指针」等价实现，杜绝 buddy() 返回悬垂指针）。 */
static void label_buddyDestroyedSlot(XObject* receiver, XVarList* args)
{
    XLabel* self = (XLabel*)receiver;
    XObject* sender;
    (void)args;
    if (!self) return;
    sender = XObject_sender(receiver);
    if (!sender || (XWidget*)sender != self->m_buddy) return;
    self->m_buddy = NULL;
    /* 对标 buddyDeleted → setBuddy(nullptr)（qlabel.cpp:1181-1185）：
       释放助记符绑定并按"无伙伴"重建显示文本（恢复字面 '&'）。 */
    label_detachBuddyShortcut(self);
    if (self->m_isTextLabel) {
        label_rebuildDisplay(self);
        label_updateLabel(self);
    } else {
        self->m_hasShortcut = false;
        self->m_mnemonicStart = -1;
        self->m_mnemonicLen = 0;
    }
}

void XLabel_setBuddy(XLabel* self, XWidget* buddy)
{
    if (!self) return;
    /* 对标 QLabel::setBuddy（qlabel.cpp:1126-1148）：先断开旧 buddy 的
     * destroyed 连接再换指针，新 buddy 非空则建立 destroyed 连接；
     * 文本标签随后 releaseShortcut + 重建助记符 + updateLabel。 */
    if (self->m_buddy)
        XObject_disconnect((XObject*)self->m_buddy,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)self, label_buddyDestroyedSlot);
    self->m_buddy = buddy;
    if (buddy)
        XObject_connect((XObject*)buddy,
                          XSignal(XObject_destroyed_signal),
                          (XObject*)self, label_buddyDestroyedSlot,
                          XConnectionType_Direct);
    if (!self->m_isTextLabel) return;
    /* 显示文本按新伙伴状态改写（'&' 去留）并重建快捷键绑定。 */
    label_rebuildDisplay(self);
    label_updateLabel(self);
}

bool XLabel_openExternalLinks(const XLabel* self)
{
    return self ? self->m_openExternalLinks : false;
}

void XLabel_setOpenExternalLinks(XLabel* self, bool open)
{
    if (!self || self->m_openExternalLinks == open) return;
    self->m_openExternalLinks = open;
    /* 对标 qlabel.cpp:640-646：标志同步下发内持控制器。 */
    if (self->m_textControl)
        XTextControl_setOpenExternalLinks(self->m_textControl, open);
}

XLabelTextInteractionFlags XLabel_textInteractionFlags(const XLabel* self)
{
    return self ? self->m_textInteractionFlags
                : (XLabelTextInteractionFlags)0;
}

void XLabel_setTextInteractionFlags(XLabel* self,
                                    XLabelTextInteractionFlags flags)
{
    XWidgetFocusPolicy policy;
    if (!self || self->m_textInteractionFlags == flags) return;
    self->m_textInteractionFlags = flags;
    /* 交互标志同步下发控制器（数值一一对应；键盘链接导航/可编辑路径
       由控制器按标志生效）。 */
    if (self->m_textControl)
        XTextControl_setTextInteractionFlags(self->m_textControl, (int)flags);
    if (flags & XLabelTextInteraction_LinksAccessibleByKeyboard)
        policy = XWidgetFocusPolicy_StrongFocus;
    else if (flags & (XLabelTextInteraction_TextSelectableByKeyboard |
                      XLabelTextInteraction_TextSelectableByMouse))
        policy = XWidgetFocusPolicy_ClickFocus;
    else
        policy = XWidgetFocusPolicy_NoFocus;
    XWidget_setFocusPolicy((XWidget*)self, policy);
    /* Qt destroys QLabel's text control when neither keyboard nor mouse
       selection remains enabled.  Any active cursor selection therefore
       becomes unavailable through hasSelectedText()/selectedText(). */
    if (self->m_effectiveTextFormat == XLabelTextFormat_PlainText &&
        (flags & (XLabelTextInteraction_TextSelectableByKeyboard |
                  XLabelTextInteraction_TextSelectableByMouse)) == 0u) {
        label_collapseSelection(self);
        self->m_textSelecting = false;
    }
    label_updateMouseTracking(self);
    XWidget_update((XWidget*)self);
}

/* ==================== 选择（对标 QLabel；程序化子集） ==================== */

void XLabel_setSelection(XLabel* self, int start, int length)
{
    int total, end;
    bool applied = false;
    if (!self) return;
    /* QLabelPrivate::needTextControl() keeps a control for rich text, for
       selectable text, or whenever the label has a non-NoFocus policy (for
       example LinksAccessibleByKeyboard sets StrongFocus).  Mirror that
       condition so programmatic selection is not rejected merely because
       the selectable flags are absent. */
    if (self->m_effectiveTextFormat == XLabelTextFormat_PlainText &&
        (self->m_textInteractionFlags &
         (XLabelTextInteraction_TextSelectableByMouse |
          XLabelTextInteraction_TextSelectableByKeyboard)) == 0u &&
        XWidget_focusPolicy((XWidget*)self) == XWidgetFocusPolicy_NoFocus)
        return;
    if (!self->m_textControl || !self->m_displayText) return;
    self->m_textSelecting = false;
    total = (int)XString_length_base((XContainer*)self->m_displayText);
    /* 对标 QLabel::setSelection（qlabel.cpp:700-710）：对 QTextCursor 做
       两次独立 setPosition——先 setPosition(start)（MoveAnchor，锚点并到
       起点），再 setPosition(start + length, KeepAnchor)。QTextCursor::
       setPosition 对每次调用单独判越界（qtextcursor.cpp:1121-1144：
       `pos < 0 || pos >= d->priv->length()` 时告警并 return，不改光标；
       文档 length = 文本长度 + 1 ⇒ 合法位置为 [0, total]），因此：
       ① start 越界 ⇒ 第一次被拒，光标保持原状；
       ② start + length 越界 ⇒ 第二次被拒，保留第一次的结果（光标停在
          start、无选区）；
       ③ 第二次有效而第一次被拒 ⇒ 位置按 KeepAnchor 相对**原锚点**移动
          （两次调用各自独立判界）；
       两次都越界才是整体无操作（不清既有选区、不重绘）。
       旧实现把「任一参数为 -1」当作清选区，与 Qt 不符——Qt 的 -1 只是
       越界位置被拒，既有选区原样保留。 */
    if (start >= 0 && start <= total) {
        int at = label_utf16ToByte(self, start);
        label_setCursorSelection(self, at, at);   /* setPosition(start), MoveAnchor */
        applied = true;
    }
    end = start + length;
    if (end >= 0 && end <= total) {
        int anchor = 0;
        label_ctlCursor(self, NULL, &anchor);     /* KeepAnchor：锚点保持不动 */
        label_setCursorSelection(self, label_utf16ToByte(self, end), anchor);
        applied = true;
    }
    if (applied)
        XWidget_update((XWidget*)self);
}

bool XLabel_hasSelectedText(const XLabel* self)
{
    int start, end;
    if (!self) return false;
    label_ctlSelectionUtf16(self, &start, &end);
    return start >= 0 && end > start;
}

XString* XLabel_selectedText(const XLabel* self)
{
    int start, end;
    XString* out;
    if (!self) return XString_create();
    label_ctlSelectionUtf16(self, &start, &end);
    if (start < 0 || end <= start)
        return XString_create();
    out = XString_mid(self->m_displayText, (size_t)start,
                      (size_t)(end - start));
    /* [对齐 Qt 6.8.3 qlabel.cpp:752-758] 跨行选区的换行以 U+2029
     * （QTextCursor::paragraphSeparator）返回——依赖该约定做段落切分
     * 的移植代码才能与 Qt 行为一致（内容维度审计 F9）。 */
    if (out && XString_contains_utf8(out, "\n", XChar_CaseSensitive))
        XString_replace_utf8(out, "\n", "\xE2\x80\xA9",
                             XChar_CaseSensitive);
    return out;
}

int XLabel_selectionStart(const XLabel* self)
{
    int start, end;
    if (!self) return -1;
    label_ctlSelectionUtf16(self, &start, &end);
    if (start < 0 || end <= start)
        return -1;
    return start;
}

/* ==================== 信号（对标 QLabel::linkActivated/linkHovered） ==================== */

void* XLabel_linkActivated_signal(XLabel* self, const XString* link)
{
    if (!self) return (void*)(size_t)XLabel_linkActivated_signal;
    label_emitLinkSignal(self, (size_t)XLabel_linkActivated_signal, link);
    return (void*)(size_t)XLabel_linkActivated_signal;
}

void* XLabel_linkHovered_signal(XLabel* self, const XString* link)
{
    if (!self) return (void*)(size_t)XLabel_linkHovered_signal;
    label_emitLinkSignal(self, (size_t)XLabel_linkHovered_signal, link);
    return (void*)(size_t)XLabel_linkHovered_signal;
}

/* ==================== 离屏绘制（扩展入口） ==================== */

void XLabel_drawContents(XLabel* self, XPainter* painter)
{
    if (!self || !painter) return;
    {
        int saved = XPainter_save(painter);
        if (saved) {
            XFrame_drawFrame((XFrame*)self, painter);
            label_drawContent(self, painter);
            XPainter_restore(painter);
        }
    }
}

#endif /* XWIDGET_ON && XFRAME_ON && XLABEL_ON */

#endif /* XGUI_ON */
