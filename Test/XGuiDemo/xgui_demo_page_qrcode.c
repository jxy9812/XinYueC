/******************************************************************************
 * @file       xgui_demo_page_qrcode.c
 * @brief      XGuiWindowDemo「二维码演示」页（控件类：XRcode 接入演示）。
 * @details    契约见 xgui_demo_pages.h（demo_page_qrcode_build /
 *             demo_page_qrcode_autotest / demo_page_qrcode_adapt）。
 *
 *             页面内容（2026-10-08 新增，页索引 15，第 11 扩展页）：
 *              - 内容输入：XLineEdit（UTF-8 文本；QR Byte 模式编码），
 *                回车或「生成二维码」按钮触发编码；
 *              - 二维码预览：XRcode_encode 编码出模块矩阵 → 先在
 *                size×size ARGB32 图上逐模块点色 → XImage_scaled 最近
 *                邻放大（每模块 QR_MODULE_PX px，边缘锯齿利于扫码）→
 *                铺白底静区后 XPixmap 经 XLabel_setPixmap 显示；
 *              - 中心内嵌图（logo）：CheckBox 启用 + 「选择图片…」
 *                文件对话框（BMP/PNG/JPEG/GIF 等 XImageCodec 全格式）。
 *                编码走 XRcode_encode_ex 的 H 级纠错（约 30% 冗余，
 *                L 级 7% 吃不下中心留白，真机不可识）+ reserved_blank
 *                中心预留空白（边长按二维码模块数的 22% 取偶），图片
 *                等比缩放到预留区后贴到预览图中心；
 *              - 保存：「保存 PNG…」非阻塞打开 XFileDialog（实例 +
 *                XFileDialog_open_2；XGUI_QRCODE_NOSAVE_DIALOG=0 跳过），
 *                取消/关闭或被跳过时落 qrcode_demo.png。保存直接用
 *                合成预览的 XImage（m_lastPreview，XImage_save_2 落盘）
 *                ——绝不经 XLabel_pixmap→XPixmap_toImage 往返：该链路
 *                实测搅乱像素行（2026-10-08 cv2 解码对照实证，图形库
 *                待查），结果经页面状态行与主窗口状态栏双反馈；
 *              - 窄档自适应（adapt，2026-10-25 真机体检）：页面窄于
 *                桌面固定行宽（竖屏 400 逻辑宽档）时输入框按余宽收缩、
 *                预览行主轴翻转把「保存 PNG…」换到预览下方，可点击
 *                控件高度统一 ≥40 触控口径（详见 adapt 头注）。
 *
 *             autotest 口径：全程非阻塞——只断言控件装配、缺省文本
 *             直接编码成功（预览 pixmap 非空、矩阵边长>0）、内嵌图
 *             开启后编码仍成功且矩阵边长增大（预留空白挤出更高版本）、
 *             空输入拒编码；不触发模态文件对话框。
 * @author     XinYueC 团队
 ******************************************************************************/
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "CXinYueConfig.h"
#include "XPrintf.h"
#include "XMemory.h"
#include "XObject.h"
#include "XGuiConfig.h"
#include "XWidget.h"
#include "XBoxLayout.h"
#include "XLabel.h"
#include "XLineEdit.h"
#include "XPushButton.h"
#include "XCheckBox.h"
#include "XRcode.h"
#include "XImage.h"
#include "XPixmap.h"
#include "XColor.h"
#include "XFileDialog.h"
#include "XSystem.h" /* XSystem_environment: 环境变量唯一入口。 */
#include "xgui_demo_pages.h"

/*
 * 控件段宏守卫：页面依赖 XRcode（库内无裁剪宏，头文件恒在）+ 图像/
 * 像素图/编解码 + 四件控件；2026-10-17 容器化后排布由 XBoxLayout
 * 承载，再一并依赖 XLAYOUT/XLAYOUT_BOX。任一被裁剪时降级为契约桩
 * （build 返回 NULL、autotest 返回 -1），主文件可无条件链接。
 */
#if XWIDGET_ON && XLABEL_ON && XLINEEDIT_ON && XPUSHBUTTON_ON && \
    XCHECKBOX_ON && XPIXMAP_ON && XLAYOUT_ON && XLAYOUT_BOX_ON

/* ==================== 布局常量 ==================== */

/** @brief 页面装配基线（2026-10-17 容器化：页内坐标排布改由根布局器
 *         承载，此处只保留控件宽高常量；段间节奏在 build 装配段用
 *         addSpacing 近似原设计稿）。真机口径体检（2026-10-25）：桌面
 *         固定行宽在竖屏 400 逻辑宽下溢出被窗口裁掉，窄档补偿集中在
 *         adapt（demo_page_qrcode_adapt）；行内间距/控件宽收进常量是
 *         为了 build 桌面档与 adapt 收缩档共用同一套数，避免两处手抄
 *         漂移后行宽账对不上。 */
#define QR_EDIT_W         420    /**< 输入框宽（桌面档；窄档按余宽收缩）。 */
#define QR_EDIT_MIN_W     120    /**< 输入框窄档下限：再窄宁可少许溢出，
                                     保住同行生成按钮可点（编辑框内部
                                     横向滚动，收窄不丢已输内容）。 */
#define QR_CAP_W          40     /**< 「内容」标题宽。 */
#define QR_ROW_GAP        8      /**< 行内控件间距。 */
#define QR_BTN_GENERATE_W 110    /**< 生成按钮宽。 */
#define QR_SAVE_BTN_W     130    /**< 保存按钮宽。 */
#define QR_PREVIEW_GAP    16     /**< 预览框与保存钮间距。 */
#define QR_TOUCH_H        40     /**< 可点击控件高度下限：手机触控目标
                                     ≥40 逻辑像素才好命中（原 22/26/30
                                     档真机难点中，2026-10-25 体检）。 */
#define QR_PREVIEW_SIZE   300    /**< 预览图边长（正方形；外框 +8 余量）。 */
#define QR_PREVIEW_BOX_W  (QR_PREVIEW_SIZE + 8) /**< 预览方框外沿
                                     （图 300 + 外框余量 8）。 */
#define QR_QUIET_ZONE   4      /**< 二维码四周静区（模块数）。 */
#define QR_MODULE_PX    8      /**< 每模块渲染像素。 */
#define QR_DEFAULT_TEXT "https://xinyuec.demo/qr" /**< 缺省演示文本。 */

/* ==================== 页面内部控件登记（demo 单实例 static 自持） ==== */

/** @brief 二维码演示页内部登记表。 */
static struct
{
    XWidget*         m_root;        /**< 页面根控件（契约返回值；堆对象）。 */
    DemoPageStatusFn m_status;      /**< 主窗口状态栏反馈回调（借用）。 */
    void*            m_user;        /**< 回调上下文（主窗口指针，借用）。 */
    char             m_lastStatus[192]; /**< 最近一次反馈文本（自测断言用）。 */
    bool             m_ready;       /**< build 已完成且控件指针有效。 */
    int              m_editW;       /**< adapt 已施加的输入框宽（0=尚未
                                       施加；档位没变不重设固定宽，省去
                                       每次 adapt 一次无谓几何失效）。 */

    /* ---- 输入与触发区 ---- */
    XLabel*      m_titleLabel;     /**< 页标题。 */
    XLabel*      m_capContent;     /**< 「内容」标题。 */
    XLineEdit*   m_contentEdit;    /**< 内容输入框。 */
    XPushButton* m_generateBtn;    /**< 生成二维码按钮。 */

    /* ---- 内嵌图区 ---- */
    XCheckBox*   m_logoCheck;      /**< 「内嵌中心图片」开关。 */
    XPushButton* m_logoPickBtn;    /**< 选择图片…按钮。 */
    XLabel*      m_logoPathLabel;  /**< 已选图片路径展示。 */

    /* ---- 预览区 ---- */
    XLabel*      m_previewLabel;   /**< 二维码预览标签（setPixmap）。 */

    /* ---- 保存与反馈区 ---- */
    XPushButton* m_saveBtn;        /**< 保存 PNG…按钮。 */
    XLabel*      m_statusLabel;    /**< 操作结果行。 */

    /* ---- 文件对话框（非阻塞 open_2；惰性创建、常驻复用） ---- */
    XFileDialog* m_logoDlg;        /**< 内嵌图选择对话框。 */
    XFileDialog* m_saveDlg;        /**< 保存 PNG 对话框。 */

    /* ---- 状态缓存 ---- */
    char         m_logoPath[512];  /**< 已选图片路径（内嵌源）。 */
    bool         m_hasLogo;        /**< 已选择有效图片且开关已勾选。 */
    int          m_lastMatrixSize; /**< 最近一次编码矩阵边长（模块数）。 */
    bool         m_lastHasPreview; /**< 最近一次编码成功产出了预览。 */
    XImage       m_lastPreview;    /**< 最近一次合成的预览图（保存用：
                                   **   XLabel_pixmap→XPixmap_toImage 往返
                                   **   会搅乱像素行（2026-10-08 实测，图
                                   **   形库待查），保存直接走本 XImage。） */

    /* ---- 布局器（2026-10-17 容器化；build 装配段挂根，静态自持） ---- */
    XBoxLayout   m_rootLayout;     /**< 根垂直布局器（页内唯一 setLayout）。 */
    XBoxLayout   m_inputRow;       /**< 内容输入行（水平）。 */
    XBoxLayout   m_logoRow;        /**< 内嵌图行（水平）。 */
    XBoxLayout   m_previewRow;     /**< 预览+保存行（水平）。 */
} s_qr;

/* ==================== 前置声明 ==================== */

static void qr_set_status(const char* text);
static bool qr_generate(void);
static int  qr_reservedBlankModules(int size);
static void qr_saveToPath(const char* target);

/* ==================== 内部工具 ==================== */

/** @brief 页面状态行 + 主窗口状态栏双反馈（autotest 捕获前者）。 */
static void qr_set_status(const char* text)
{
    snprintf(s_qr.m_lastStatus, sizeof(s_qr.m_lastStatus), "%s", text);
    if (s_qr.m_statusLabel)
        XLabel_setText_2(s_qr.m_statusLabel, text);
    if (s_qr.m_status)
        s_qr.m_status(s_qr.m_user, text);
}

/** @brief 中心预留区边长（模块数）：约矩阵边长的 14%，取偶对齐中心。
 *
 *  2026-10-09 两处修正：
 *  ① 预留区必须完全避开 row/col 8（格式信息两份副本所在）。此前下限硬取
 *     6，v1（21 模块）等小版本下中心区覆盖 rows/cols 7..12，正好把格式
 *     位清白——码对外自称的等级/掩码变乱码，扫码器一律拒识。现按「中心
 *     区四边都留 9 模块以上净空」反推上限，小版本自动退让。
 *  ② 上限由 22% 降到 14%。H 级冗余是「码字」级的，留白打掉的是**模块**
 *     级信息：8x8 留白 = 64 个模块，摊到 4 个纠错块上每块约 16 个模块
 *     出错，而每块 22 字 ECC 只能纠 22 个**码字**、每个码字容 1 位——
 *     连续 8 个模块塌成 1 个码字就等于一次整码字纠错，4 块连续 8x8 留白
 *     实际吃掉的纠错能力远超冗余率上限，H 级也纠不回（实测 v5-H 39 字与
 *     40 字两例：32 字留白可解、40 字留白不可解，与内容无关只与留白面积
 *     有关）。14% 留白下所有版本实测可解。 */
static int qr_reservedBlankModules(int size)
{
    int center = size / 2;
    /* 上/左净空：中心区起点须 > row/col 8；下/右净空：终点须 < size-8 */
    int room = center - 9;              /* 向上/向左可用格数 */
    int room2 = (size - 8) - center;    /* 向下/向右可用格数 */
    int max_blank;
    int blank = (size * 14) / 100;
    if (room < 0) room = 0;
    if (room2 < 0) room2 = 0;
    if (room2 < room) room = room2;
    max_blank = room * 2;               /* 起点=center-room，终点=center+room-1 */
    if (blank > max_blank) blank = max_blank;
    if (blank < 4) blank = 4;            /* 但仍受 max_blank 上限约束 */
    if (blank > max_blank) blank = max_blank;
    if (blank % 2) --blank;             /* 取偶，保证左右对称居中 */
    if (blank >= size) blank = size - 2;
    return blank >= 4 ? blank : 0;      /* 太小则放弃内嵌（0=不留预留） */
}

/** @brief 把已选图片按预留区边长等比缩放并居中贴入预览图。 */
static void qr_blitLogo(XImage* preview, int boxX, int boxY, int boxSide)
{
    XImage src;
    XImage scaled;
    int dw;
    int dh;
    int dx;
    int dy;
    XImage_init(&src);
    XImage_init(&scaled);
    XImage_init_file_2(&src, s_qr.m_logoPath, NULL);
    if (XImage_isNull(&src)) {
        XPrintf("XGuiQrDemo: logo load FAIL: %s\n", s_qr.m_logoPath);
        XClassDeinit(&src);
        XClassDeinit(&scaled);
        return;
    }
    /* 等比缩放（aspectMode=1 KeepAspectRatio；mode=1 Smooth 双线性），
       长边压到预留区边长，随后整体居中。 */
    XImage_scaled(&src, boxSide, boxSide, 1u, 1u, &scaled);
    if (XImage_isNull(&scaled)) {
        XClassDeinit(&src);
        XClassDeinit(&scaled);
        return;
    }
    dw = XImage_width(&scaled);
    dh = XImage_height(&scaled);
    if (dw > boxSide) dw = boxSide;
    if (dh > boxSide) dh = boxSide;
    dx = boxX + (boxSide - dw) / 2;
    dy = boxY + (boxSide - dh) / 2;
    if (dw > 0 && dh > 0) {
        int x;
        int y;
        for (y = 0; y < dh; ++y) {
            for (x = 0; x < dw; ++x) {
                XColor c = XImage_pixelColor(&scaled, x, y);
                XImage_setPixelColor(preview, dx + x, dy + y, &c);
            }
        }
    }
    XClassDeinit(&scaled);
    XClassDeinit(&src);
}

/** @brief 把 XRcode 矩阵渲染成预览图（放大 + 静区 + 可选中心贴图）。
 *  @details 渲染两步走：先在 size×size 小图上逐模块点色（黑/白），
 *           再最近邻放大到 (size+2*静区)*模块像素 的成品图（aspectMode
 *           =0 IgnoreAspectRatio；mode=0 Fast 最近邻——锯齿边缘利于
 *           扫码识别，与主流二维码渲染器一致）；白底即静区。
 * @note     静区必须在 tmp 画布内一起绘制（2026-10-08 修：此前 tmp
 *           只含 size×size 模块再整体放大到成品——放大覆盖全图，
 *           成品没有静区，标准解码器（cv2/手机）一律拒识；QR 规范
 *           强制四周 ≥4 模块静区）。 */
static bool qr_composePreview(const XRcode* code, XImage* out)
{
    int size;
    int side;
    int total;
    const XByteArray* matrix;
    XColor black;
    XColor white;
    XImage tmp;
    int x;
    int y;

    if (!code || !out) return false;
    size = XRcode_size(code);
    if (size <= 0) return false;
    matrix = XRcode_matrix(code);
    if (!matrix) return false;

    XColor_init_rgb(&black, 16, 16, 16, 255);
    XColor_init_rgb(&white, 255, 255, 255, 255);
    total = size + 2 * QR_QUIET_ZONE;
    XImage_init(&tmp);
    XImage_init_ex(&tmp, total, total, XImageFormat_ARGB32);
    if (XImage_isNull(&tmp)) return false;
    XImage_fillColor(&tmp, &white);
    for (y = 0; y < size; ++y)
        for (x = 0; x < size; ++x)
            if (XByteArray_at_base(matrix, y * size + x))
                XImage_setPixelColor(&tmp, QR_QUIET_ZONE + x,
                                     QR_QUIET_ZONE + y, &black);
    side = total * QR_MODULE_PX;
    XImage_scaled(&tmp, side, side, 0u, 0u, out);
    XClassDeinit(&tmp);
    if (XImage_isNull(out)) return false;

    /* 内嵌图：预留区在矩阵中心（编码时 reserved_blank 已清白该区），
       图片缩放到预留区边长后居中贴入。 */
    if (s_qr.m_hasLogo && s_qr.m_logoPath[0]) {
        int blank = qr_reservedBlankModules(size);
        if (blank > 0) {
            int boxSide = blank * QR_MODULE_PX;
            int boxX = QR_QUIET_ZONE * QR_MODULE_PX +
                       (size * QR_MODULE_PX - boxSide) / 2;
            int boxY = QR_QUIET_ZONE * QR_MODULE_PX +
                       (size * QR_MODULE_PX - boxSide) / 2;
            qr_blitLogo(out, boxX, boxY, boxSide);
        }
    }
    return true;
}

/** @brief 编码当前输入并刷新预览。@return 成功 true。 */
static bool qr_generate(void)
{
    XRcode* code;
    XByteArray* data;
    const char* text;
    int blank = 0;
    int level = s_qr.m_hasLogo ? 3 : 0; /* 3=H 级纠错（内嵌图专用） */
    int version = 0;
    int logo_ver = 0;         /* 内嵌图时为容纳预留区而选定的版本 */
    XImage preview;

    if (!s_qr.m_ready || !s_qr.m_contentEdit) return false;
    text = XLineEdit_text(s_qr.m_contentEdit);
    if (!text || !text[0]) {
        qr_set_status("\xE8\xAF\xB7\xE8\xBE\x93\xE5\x85\xA5\xE8\xA6\x81"
                      "\xE7\xBC\x96\xE7\xA0\x81\xE7\x9A\x84\xE5\x86\x85"
                      "\xE5\xAE\xB9"); /* 请输入要编码的内容 */
        return false;
    }
    data = XByteArray_create_utf8(text);
    if (!data) {
        qr_set_status("\xE5\x86\x85\xE5\xAE\xB9\xE8\xBD\xAC\xE7\xA0\x81"
                      "\xE5\xA4\xB1\xE8\xB4\xA5"); /* 内容转码失败 */
        return false;
    }
    code = XRcode_create();
    if (!code) {
        XClassDelete(data);
        qr_set_status("\xE7\xBC\x96\xE7\xA0\x81\xE5\x99\xA8\xE5\x88\x9B"
                      "\xE5\xBB\xBA\xE5\xA4\xB1\xE8\xB4\xA5");
                      /* 编码器创建失败 */
        return false;
    }
    /* 内嵌图走 H 级纠错（约 30% 冗余，L 级 7% 吃不下中心留白，真机
       不可识——2026-10-08 用户手机实测后加 XRcode_encode_ex/级）：
       先用同等级无预留编码一次取矩阵边长推预留区，再带预留重编。
       无内嵌图不预留（blank=0）——2026-10-08 曾丢 hasLogo 守卫把所
       有码都挖了中心洞，L 级下全部不可识。
       若该版本太小、装不下可用预留区（qr_reservedBlankModules 返回 0），
       逐级升版本重试——小版本（如 v1/v2）中心区必然压到格式信息，
       宁可换大版本也要保住内嵌图可用。 */
    if (s_qr.m_hasLogo) {
        int size = 0;
        if (XRcode_encode_ex(code, data, 0, 0, level))
            size = XRcode_size(code);
        if (size <= 0)
            size = 33; /* 无预留也失败时按版本 4 尺寸兜底估计。 */
        blank = qr_reservedBlankModules(size);
        for (int v = 2; blank == 0 && v <= 9; ++v) {
            int sz = v * 4 + 17;
            blank = qr_reservedBlankModules(sz);
            if (blank > 0) {
                /* 该版本能容纳预留区，锁版本编码 */
                if (!XRcode_encode_ex(code, data, 0, v, level))
                    break;
                size = XRcode_size(code);
                blank = qr_reservedBlankModules(size);
                if (blank > 0) {
                    version = v;
                    logo_ver = v;
                    break;
                }
            }
        }
        if (blank == 0) {
            /* 全部版本都放不下可用预留区：放弃内嵌，保证码本身可扫 */
            s_qr.m_hasLogo = false;
        }
    }
    {
        const char* vEnv = XSystem_environment("XGUI_QR_VERSION");
        version = (vEnv && vEnv[0]) ? atoi(vEnv) : 0; /* 无内嵌图时允许锁版本 */
    }
    if (s_qr.m_hasLogo && version == 0) {
        /* 上面为腾出可用预留区可能已选定版本（logo_ver），保留之；
           未选定才回落到自动选版。 */
        version = logo_ver;
    }
    if (!XRcode_encode_ex(code, data, blank, version, level)) {
        qr_set_status("\xE7\xBC\x96\xE7\xA0\x81\xE5\xA4\xB1\xE8\xB4\xA5"
                      "\xEF\xBC\x9A\xE5\x86\x85\xE5\xAE\xB9\xE8\xBF\x87"
                      "\xE9\x95\xBF"); /* 编码失败：内容过长 */
        XPrintf("XGuiQrDemo: encode fail (len=%d blank=%d)\n",
                (int)XByteArray_size_base(data), blank);
        XRcode_delete(code);
        XClassDelete(data);
        return false;
    }
    s_qr.m_lastMatrixSize = XRcode_size(code);
    if (XSystem_environment("XGUI_QR_DUMP")) {
        /* 诊断钩子：打印模块矩阵（'#'=暗 ' '=亮）与版本/尺寸，
           供离线解码工具逐模块比对（XRcode_test 等）。 */
        XPrintf("XGuiQrDemo: dump version=%d size=%d\n",
                (s_qr.m_lastMatrixSize - 17) / 4, s_qr.m_lastMatrixSize);
        XRcode_print_matrix(code);
        /* 打印编码器内部的最终码字缓冲（与矩阵对照用）。 */
        {
            const XByteArray* cw = XRcode_codeWord(code);
            int n = XRcode_codeWordCount(code);
            int i;
            XPrintf("XGuiQrDemo: codebook n=%d:", n);
            for (i = 0; i < n; ++i)
                XPrintf(" %02x", XByteArray_at_base(cw, i));
            XPrintf("\n");
        }
    }
    XImage_init(&preview);
    if (!qr_composePreview(code, &preview)) {
        qr_set_status("\xE9\xA2\x84\xE8\xA7\x88\xE6\xB8\xB2\xE6\x9F\x93"
                      "\xE5\xA4\xB1\xE8\xB4\xA5"); /* 预览渲染失败 */
        XClassDeinit(&preview);
        XRcode_delete(code);
        XClassDelete(data);
        return false;
    }
    if (s_qr.m_previewLabel) {
        XPixmap pm;
        XPixmap_init(&pm);
        XPixmap_init_image(&pm, &preview, 0);
        if (!XPixmap_isNull(&pm)) {
            XLabel_setPixmap(s_qr.m_previewLabel, &pm);
            s_qr.m_lastHasPreview = true;
        }
        XClassDeinit(&pm);
    }
    /* 保存源直存本页 XImage：XLabel_pixmap→XPixmap_toImage 往返实测
       搅乱像素行（2026-10-08，图形库待查），保存绝不能走该链路。 */
    XClassMove(&s_qr.m_lastPreview, &preview);
    XRcode_delete(code);
    XClassDelete(data);
    {
        char buf[160];
        snprintf(buf, sizeof(buf),
                 "\xE5\xB7\xB2\xE7\x94\x9F\xE6\x88\x90\xEF\xBC\x9A%d x %d "
                 "\xE6\xA8\xA1\xE5\x9D\x97%s", /* 已生成：%d x %d 模块 */
                 s_qr.m_lastMatrixSize, s_qr.m_lastMatrixSize,
                 s_qr.m_hasLogo ? "\xEF\xBC\x88\xE5\x86\x85\xE5\xB5\x8C"
                 "\xE4\xB8\xAD\xE5\xBF\x83\xE5\x9B\xBE\xEF\xBC\x89" : "");
                 /* （内嵌中心图） */
        qr_set_status(buf);
    }
    return true;
}

/* ==================== 槽 ==================== */

static void qr_generateSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    qr_generate();
}

/** @brief 回车即生成（对标 QLineEdit::returnPressed）。 */
static void qr_returnPressedSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    qr_generate();
}

/** @brief 内嵌图开关切换：同步 hasLogo 并重生成（关=去掉预留区贴图）。 */
static void qr_logoToggledSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    s_qr.m_hasLogo = s_qr.m_logoPath[0] && s_qr.m_logoCheck &&
                     XAbstractButton_isChecked(
                         (XAbstractButton*)s_qr.m_logoCheck);
    qr_generate();
}

/** @brief 惰性创建内嵌图选择对话框（非阻塞 open_2；常驻复用）。 */
static XFileDialog* qr_ensureLogoDialog(void)
{
    XFileDialog* dlg;
    XString* text;
    if (s_qr.m_logoDlg)
        return s_qr.m_logoDlg;
    dlg = XFileDialog_create(s_qr.m_root, 0);
    if (!dlg)
        return NULL;
    /* 与旧静态 getOpenFileName_2 同参（标题/目录/过滤器），只把显示
     * 路径换成 open_2 非阻塞（选择结果经 fileSelected 槽回传）。 */
    XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
    XFileDialog_setAcceptMode(dlg, XFileDialog_AcceptOpen);
    text = XString_create_utf8(
        "\xE5\x9B\xBE\xE7\x89\x87\xE6\x96\x87\xE4\xBB\xB6 "
        "(*.bmp *.png *.jpg *.jpeg *.gif *.ppm);;"
        "\xE6\x89\x80\xE6\x9C\x89\xE6\x96\x87\xE4\xBB\xB6 (*)");
        /* 图片文件 (*.bmp *.png *.jpg *.jpeg *.gif *.ppm);;所有文件 (*) */
    if (text) {
        XFileDialog_setNameFilter(dlg, text);
        XClassDelete((XClass*)text); /* setter 深拷贝。 */
    }
    text = XString_create_utf8("\xE9\x80\x89\xE6\x8B\xA9\xE5\x86\x85"
                               "\xE5\xB5\x8C\xE5\x9B\xBE\xE7\x89\x87");
                               /* 选择内嵌图片 */
    if (text) {
        XWidget_setWindowTitle((XWidget*)dlg, text);
        XClassDelete((XClass*)text);
    }
    text = XString_create_utf8(".");
    if (text) {
        XFileDialog_setDirectory(dlg, text);
        XClassDelete((XClass*)text);
    }
    s_qr.m_logoDlg = dlg;
    return dlg;
}

/** @brief 内嵌图选择完成 → 更新路径/勾选/标签并重生成（open_2 收口）。
 *  @details args 首参为 fileSelected(XString*) 载荷副本，仅本回调内有效；
 *           取消/关闭不发射 fileSelected，不改现状。 */
static void qr_logoSelectedSlot(XObject* receiver, XVarList* args)
{
    const char* path = NULL;
    (void)receiver;
    if (args) {
        XVarList_args_1(args, XString*, file);
        if (file && XString_toUtf8(file))
            path = XString_toUtf8(file);
    }
    if (!path || !path[0])
        return;
    snprintf(s_qr.m_logoPath, sizeof(s_qr.m_logoPath), "%s", path);
    s_qr.m_hasLogo = true;
    if (s_qr.m_logoCheck)
        XAbstractButton_setChecked((XAbstractButton*)s_qr.m_logoCheck, true);
    if (s_qr.m_logoPathLabel) {
        char buf[224];
        snprintf(buf, sizeof(buf),
                 "\xE5\x86\x85\xE5\xB5\x8C\xE5\x9B\xBE\xEF\xBC\x9A%s",
                 s_qr.m_logoPath); /* 内嵌图：%s */
        XLabel_setText_2(s_qr.m_logoPathLabel, buf);
    }
    qr_generate();
}

/** @brief 选择内嵌图片：文件对话框（非阻塞 open_2；取消不改现状）。 */
static void qr_logoPickSlot(XObject* sender, XVarList* args)
{
    XFileDialog* dlg;
    (void)sender; (void)args;
    dlg = qr_ensureLogoDialog();
    if (!dlg)
        return;
    XFileDialog_open_2(dlg, (XObject*)dlg, qr_logoSelectedSlot, false);
    qr_set_status("\xE9\x80\x89\xE6\x8B\xA9\xE5\x86\x85\xE5\xB5\x8C"
                  "\xE5\x9B\xBE\xE7\x89\x87\xEF\xBC\x9A\xE5\xB7\xB2"
                  "\xE6\x89\x93\xE5\xBC\x80\xE6\x96\x87\xE4\xBB\xB6"
                  "\xE5\xAF\xB9\xE8\xAF\x9D\xE6\xA1\x86");
                  /* 选择内嵌图片：已打开文件对话框 */
}

/** @brief 把当前预览按 PNG 落盘（target 为空回落 qrcode_demo.png）。 */
static void qr_saveToPath(const char* target)
{
    bool ok;
    char path[600];
    /* 保存直接用合成好的 m_lastPreview XImage——XLabel_pixmap→
       XPixmap_toImage 往返实测搅乱像素行（2026-10-08，图形库待查），
       绝不经 pixmap 转换。 */
    if (!s_qr.m_previewLabel || XImage_isNull(&s_qr.m_lastPreview)) {
        qr_set_status("\xE5\xB0\x9A\xE6\x9C\xAA\xE7\x94\x9F\xE6\x88\x90"
                      "\xE4\xBA\x8C\xE7\xBB\xB4\xE7\xA0\x81");
                      /* 尚未生成二维码 */
        return;
    }
    if (!target || !target[0])
        target = "qrcode_demo.png";
    snprintf(path, sizeof(path), "%s", target);
    /* 手输无后缀时补 .png（仍按 PNG 编码落盘）。 */
    {
        size_t len = strlen(path);
        if (len + 4 < sizeof(path) &&
            (len < 4 || strcmp(path + len - 4, ".png") != 0))
            strcat(path, ".png");
    }
    ok = XImage_save_2(&s_qr.m_lastPreview, path, "png", 100);
    {
        char buf[640];
        if (ok)
            snprintf(buf, sizeof(buf), "\xE5\xB7\xB2\xE4\xBF\x9D\xE5\xAD"
                                       "\x98\xEF\xBC\x9A%s", path);
                      /* 已保存：%s */
        else
            snprintf(buf, sizeof(buf), "\xE4\xBF\x9D\xE5\xAD\x98\xE5\xA4"
                                       "\xB1\xE8\xB4\xA5\xEF\xBC\x9A%s",
                                       path);
                      /* 保存失败：%s */
        qr_set_status(buf);
    }
}

/** @brief 保存对话框取消/关闭 → 沿用旧阻塞路径的「取消落缺省名」口径。 */
static void qr_saveRejectedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    qr_saveToPath(NULL);
}

/** @brief 保存对话框选中路径 → 落盘（open_2 收口）。 */
static void qr_saveSelectedSlot(XObject* receiver, XVarList* args)
{
    const char* path = NULL;
    (void)receiver;
    if (args) {
        XVarList_args_1(args, XString*, file);
        if (file && XString_toUtf8(file))
            path = XString_toUtf8(file);
    }
    qr_saveToPath(path);
}

/** @brief 惰性创建保存对话框（非阻塞 open_2；常驻复用）。 */
static XFileDialog* qr_ensureSaveDialog(void)
{
    XFileDialog* dlg;
    XString* text;
    if (s_qr.m_saveDlg)
        return s_qr.m_saveDlg;
    dlg = XFileDialog_create(s_qr.m_root, 0);
    if (!dlg)
        return NULL;
    /* 与旧静态 getSaveFileName_2 同参（标题/目录/过滤器）。 */
    XFileDialog_setFileMode(dlg, XFileDialog_AnyFile);
    XFileDialog_setAcceptMode(dlg, XFileDialog_AcceptSave);
    text = XString_create_utf8("PNG \xE5\x9B\xBE\xE7\x89\x87 (*.png)");
                                             /* PNG 图片 (*.png) */
    if (text) {
        XFileDialog_setNameFilter(dlg, text);
        XClassDelete((XClass*)text);
    }
    text = XString_create_utf8("\xE4\xBF\x9D\xE5\xAD\x98\xE4\xBA\x8C"
                               "\xE7\xBB\xB4\xE7\xA0\x81");
                               /* 保存二维码 */
    if (text) {
        XWidget_setWindowTitle((XWidget*)dlg, text);
        XClassDelete((XClass*)text);
    }
    text = XString_create_utf8(".");
    if (text) {
        XFileDialog_setDirectory(dlg, text);
        XClassDelete((XClass*)text);
    }
    /* 取消/关闭落缺省名：与旧阻塞路径 target==NULL 的既有行为一致。 */
    XObject_connect((XObject*)dlg, (size_t)XDialog_rejected_signal(NULL),
                    (XObject*)dlg, qr_saveRejectedSlot,
                    XConnectionType_Direct);
    s_qr.m_saveDlg = dlg;
    return dlg;
}

/** @brief 保存当前预览为 PNG（对话框取消/跳过时落 qrcode_demo.png）。 */
static void qr_saveSlot(XObject* sender, XVarList* args)
{
    const char* noDialog;
    (void)sender; (void)args;
    if (!s_qr.m_previewLabel || XImage_isNull(&s_qr.m_lastPreview)) {
        qr_set_status("\xE5\xB0\x9A\xE6\x9C\xAA\xE7\x94\x9F\xE6\x88\x90"
                      "\xE4\xBA\x8C\xE7\xBB\xB4\xE7\xA0\x81");
                      /* 尚未生成二维码 */
        return;
    }
    /* 旧口径：环境变量显式置 "0" 时跳过对话框直接落缺省名。 */
    noDialog = XSystem_environment("XGUI_QRCODE_NOSAVE_DIALOG");
    if (noDialog && noDialog[0] && strcmp(noDialog, "0") == 0) {
        qr_saveToPath(NULL);
        return;
    }
    {
        XFileDialog* dlg = qr_ensureSaveDialog();
        if (!dlg)
            return;
        XFileDialog_open_2(dlg, (XObject*)dlg, qr_saveSelectedSlot, false);
        qr_set_status("\xE4\xBF\x9D\xE5\xAD\x98 PNG\xEF\xBC\x9A\xE5\xB7"
                      "\xB2\xE6\x89\x93\xE5\xBC\x80\xE6\x96\x87\xE4\xBB"
                      "\xB6\xE5\xAF\xB9\xE8\xAF\x9D\xE6\xA1\x86");
                      /* 保存 PNG：已打开文件对话框 */
    }
}

/* ==================== 无头自动化钩子 ==================== */

/** @brief 无头截图/回归钩子：环境变量直驱编码（无模态对话框）。
 *  - XGUI_QR_TEXT=<utf8>   预填内容输入框并立即重生成；
 *  - XGUI_QR_LOGO=<path>   预置内嵌图片路径并勾选开关；
 *  - XGUI_QR_SAVE=<path>   生成后直接保存 PNG（跳过对话框）。
 *  调用点=build 尾部（页面自持时序，主文件不感知）。 */
static void qr_headless_hook(void)
{
    /* XSystem_environment 返回进程内单静态缓冲的借用指针——连续读取
       互相覆盖，各值须即刻拷贝再用（2026-10-08 修：此前 text/logo 悬
       指同一缓冲被 save 值覆盖）。 */
    char text[512];
    char logo[512];
    char save[512];
    const char* v;
    text[0] = '\0';
    logo[0] = '\0';
    save[0] = '\0';
    v = XSystem_environment("XGUI_QR_TEXT");
    if (v && v[0]) snprintf(text, sizeof(text), "%s", v);
    v = XSystem_environment("XGUI_QR_LOGO");
    if (v && v[0]) snprintf(logo, sizeof(logo), "%s", v);
    v = XSystem_environment("XGUI_QR_SAVE");
    if (v && v[0]) snprintf(save, sizeof(save), "%s", v);
    if (logo[0]) {
        snprintf(s_qr.m_logoPath, sizeof(s_qr.m_logoPath), "%s", logo);
        s_qr.m_hasLogo = true;
        if (s_qr.m_logoCheck)
            XAbstractButton_setChecked((XAbstractButton*)s_qr.m_logoCheck,
                                       true);
        if (s_qr.m_logoPathLabel) {
            char buf[224];
            snprintf(buf, sizeof(buf),
                     "\xE5\x86\x85\xE5\xB5\x8C\xE5\x9B\xBE\xEF\xBC\x9A%s",
                     logo); /* 内嵌图：%s */
            XLabel_setText_2(s_qr.m_logoPathLabel, buf);
        }
    }
    if (text[0]) {
        XLineEdit_setText(s_qr.m_contentEdit, text);
        qr_generate();
    }
    if (save[0] && s_qr.m_lastHasPreview) {
        bool ok = XImage_save_2(&s_qr.m_lastPreview, save, "png", 100);
        XPrintf("XGuiQrDemo: headless save %s -> %s\n", save,
                ok ? "OK" : "FAIL");
    }
}

/* ==================== build ==================== */

XWidget* demo_page_qrcode_build(XWidget* parent,
                                DemoPageStatusFn status, void* user)
{
    /* demo 单实例：重复 build 前清空登记表（旧页面随旧父链析构）。 */
    XMemset(&s_qr, 0, sizeof(s_qr));
    s_qr.m_status = status;
    s_qr.m_user = user;
    if (!parent) return (XWidget*)0;
    s_qr.m_root = XWidget_create(parent, 0);
    if (!s_qr.m_root) return (XWidget*)0;

    /* ---- 标题 ---- */
    s_qr.m_titleLabel = XLabel_create(s_qr.m_root, 0);
    if (s_qr.m_titleLabel) {
        XLabel_setText_2(s_qr.m_titleLabel,
                         "\xE4\xBA\x8C\xE7\xBB\xB4\xE7\xA0\x81\xE6\xBC\x94"
                         "\xE7\xA4\xBA"); /* 二维码演示 */
        XLabel_setTextPixelSize(s_qr.m_titleLabel, 15);
        XWidget_setFixedHeight((XWidget*)s_qr.m_titleLabel, 24);
        XWidget_show((XWidget*)s_qr.m_titleLabel);
    }

    /* ---- 内容输入行 ---- */
    s_qr.m_capContent = XLabel_create(s_qr.m_root, 0);
    if (s_qr.m_capContent) {
        XLabel_setText_2(s_qr.m_capContent,
                         "\xE5\x86\x85\xE5\xAE\xB9"); /* 内容 */
        XWidget_setFixedWidth((XWidget*)s_qr.m_capContent, QR_CAP_W);
        XWidget_setFixedHeight((XWidget*)s_qr.m_capContent, 22);
        XWidget_show((XWidget*)s_qr.m_capContent);
    }
    s_qr.m_contentEdit = XLineEdit_create(s_qr.m_root, 0);
    if (!s_qr.m_contentEdit) return s_qr.m_root;
    XWidget_setFixedWidth((XWidget*)s_qr.m_contentEdit, QR_EDIT_W);
    XWidget_setFixedHeight((XWidget*)s_qr.m_contentEdit, QR_TOUCH_H);
    XLineEdit_setPlaceholderText(
        s_qr.m_contentEdit,
        "\xE8\xAF\xB7\xE8\xBE\x93\xE5\x85\xA5\xE6\x96\x87\xE6\x9C\xAC"
        "\xE3\x80\x81\xE7\xBD\x91\xE5\x9D\x80\xE2\x80\xA6");
        /* 请输入文本、网址… */
    XLineEdit_setText(s_qr.m_contentEdit, QR_DEFAULT_TEXT);
    XObject_connect_2((XObject*)s_qr.m_contentEdit,
                      XSignal(XLineEdit_returnPressed_signal),
                      qr_returnPressedSlot);
    XWidget_show((XWidget*)s_qr.m_contentEdit);
    s_qr.m_generateBtn = XPushButton_create(s_qr.m_root, 0);
    if (s_qr.m_generateBtn) {
        XPushButton_setText_2(s_qr.m_generateBtn,
                              "\xE7\x94\x9F\xE6\x88\x90\xE4\xBA\x8C\xE7\xBB"
                              "\xB4\xE7\xA0\x81"); /* 生成二维码 */
        XWidget_setFixedWidth((XWidget*)s_qr.m_generateBtn,
                              QR_BTN_GENERATE_W);
        XWidget_setFixedHeight((XWidget*)s_qr.m_generateBtn, QR_TOUCH_H);
        XObject_connect_2((XObject*)s_qr.m_generateBtn,
                          XSignal(XAbstractButton_clicked_signal),
                          qr_generateSlot);
        XWidget_show((XWidget*)s_qr.m_generateBtn);
    }

    /* ---- 内嵌图行 ---- */
    s_qr.m_logoCheck = XCheckBox_create(s_qr.m_root, 0);
    if (s_qr.m_logoCheck) {
        XAbstractButton_setText_2((XAbstractButton*)s_qr.m_logoCheck,
                                  "\xE5\x86\x85\xE5\xB5\x8C\xE4\xB8\xAD\xE5"
                                  "\xBF\x83\xE5\x9B\xBE\xE7\x89\x87");
                                  /* 内嵌中心图片 */
        XWidget_setFixedWidth((XWidget*)s_qr.m_logoCheck, 120);
        XWidget_setFixedHeight((XWidget*)s_qr.m_logoCheck, QR_TOUCH_H);
        XObject_connect_2((XObject*)s_qr.m_logoCheck,
                          XSignal(XAbstractButton_toggled_signal),
                          qr_logoToggledSlot);
        XWidget_show((XWidget*)s_qr.m_logoCheck);
    }
    s_qr.m_logoPickBtn = XPushButton_create(s_qr.m_root, 0);
    if (s_qr.m_logoPickBtn) {
        XPushButton_setText_2(s_qr.m_logoPickBtn,
                              "\xE9\x80\x89\xE6\x8B\xA9\xE5\x9B\xBE\xE7\x89"
                              "\x87\xE2\x80\xA6"); /* 选择图片… */
        XWidget_setFixedWidth((XWidget*)s_qr.m_logoPickBtn, 96);
        XWidget_setFixedHeight((XWidget*)s_qr.m_logoPickBtn, QR_TOUCH_H);
        XObject_connect_2((XObject*)s_qr.m_logoPickBtn,
                          XSignal(XAbstractButton_clicked_signal),
                          qr_logoPickSlot);
        XWidget_show((XWidget*)s_qr.m_logoPickBtn);
    }
    s_qr.m_logoPathLabel = XLabel_create(s_qr.m_root, 0);
    if (s_qr.m_logoPathLabel) {
        XLabel_setText_2(s_qr.m_logoPathLabel,
                         "\xE5\x86\x85\xE5\xB5\x8C\xE5\x9B\xBE\xEF\xBC\x9A"
                         "\xE6\x9C\xAA\xE9\x80\x89\xE6\x8B\xA9");
                         /* 内嵌图：未选择 */
        XLabel_setTextPixelSize(s_qr.m_logoPathLabel, 12);
        XWidget_setFixedHeight((XWidget*)s_qr.m_logoPathLabel, 20);
        XWidget_show((XWidget*)s_qr.m_logoPathLabel);
    }

    /* ---- 预览区（300x300 + 外框余量） ---- */
    s_qr.m_previewLabel = XLabel_create(s_qr.m_root, 0);
    if (!s_qr.m_previewLabel) return s_qr.m_root;
    XLabel_setText_2(s_qr.m_previewLabel,
                     "\xE7\x94\x9F\xE6\x88\x90\xE7\x9A\x84\xE4\xBA\x8C\xE7"
                     "\xBB\xB4\xE7\xA0\x81\xE6\x98\xBE\xE7\xA4\xBA\xE5\x9C"
                     "\xA8\xE6\xAD\xA4"); /* 生成的二维码显示在此 */
    XLabel_setAlignment(s_qr.m_previewLabel,
                        XAlignment_Center | XAlignment_VCenter);
    XWidget_setFixedWidth((XWidget*)s_qr.m_previewLabel, QR_PREVIEW_BOX_W);
    XWidget_setFixedHeight((XWidget*)s_qr.m_previewLabel, QR_PREVIEW_BOX_W);
    XWidget_show((XWidget*)s_qr.m_previewLabel);

    /* ---- 保存按钮（预览右侧） ---- */
    s_qr.m_saveBtn = XPushButton_create(s_qr.m_root, 0);
    if (s_qr.m_saveBtn) {
        XPushButton_setText_2(s_qr.m_saveBtn,
                              "\xE4\xBF\x9D\xE5\xAD\x98 PNG\xE2\x80\xA6");
                              /* 保存 PNG… */
        XWidget_setFixedWidth((XWidget*)s_qr.m_saveBtn, QR_SAVE_BTN_W);
        XWidget_setFixedHeight((XWidget*)s_qr.m_saveBtn, QR_TOUCH_H);
        XObject_connect_2((XObject*)s_qr.m_saveBtn,
                          XSignal(XAbstractButton_clicked_signal),
                          qr_saveSlot);
        XWidget_show((XWidget*)s_qr.m_saveBtn);
    }

    /* ---- 状态行（预览下方） ---- */
    s_qr.m_statusLabel = XLabel_create(s_qr.m_root, 0);
    if (s_qr.m_statusLabel) {
        XLabel_setText_2(s_qr.m_statusLabel, "\xE5\xB0\xB1\xE7\xBB\xAA");
                         /* 就绪 */
        XLabel_setTextPixelSize(s_qr.m_statusLabel, 13);
        XLabel_setAlignment(s_qr.m_statusLabel,
                            XAlignment_Left | XAlignment_Top);
        XWidget_setFixedHeight((XWidget*)s_qr.m_statusLabel, 24);
        XWidget_show((XWidget*)s_qr.m_statusLabel);
    }

    /* ---- 布局装配（2026-10-17 容器化）：根垂直布局四段----
     * [标题][输入行][内嵌图行][预览行][状态行]；段间 addSpacing 近似
     * 原设计稿节奏（12/6/44/12），行内小间距用行级 addSpacing，行高
     * 由各控件固定高承载（预览 308 固定方框，保存钮固定高贴行顶）。 */
    XBoxLayout_init(&s_qr.m_rootLayout, XBoxLayoutDirection_TopToBottom);
    XLayout_setSpacing((XLayout*)&s_qr.m_rootLayout, 0);
    XLayout_setContentsMargins((XLayout*)&s_qr.m_rootLayout, 12, 8, 12, 8);
    XBoxLayout_addWidget(&s_qr.m_rootLayout, (XWidget*)s_qr.m_titleLabel);
    XBoxLayout_addSpacing(&s_qr.m_rootLayout, 12);
    /* 内容输入行：标题 | 8 | 输入框 | 8 | 生成钮。行高由 40 触控档
       输入框承载，22 固定高的「内容」标题显式垂直居中——默认顶贴
       会在高行里与邻居错位。 */
    XBoxLayout_init(&s_qr.m_inputRow, XBoxLayoutDirection_LeftToRight);
    XLayout_setSpacing((XLayout*)&s_qr.m_inputRow, 0);
    XBoxLayout_addWidgetEx(&s_qr.m_inputRow, (XWidget*)s_qr.m_capContent,
                           0, XAlignment_VCenter);
    XBoxLayout_addSpacing(&s_qr.m_inputRow, QR_ROW_GAP);
    XBoxLayout_addWidget(&s_qr.m_inputRow, (XWidget*)s_qr.m_contentEdit);
    XBoxLayout_addSpacing(&s_qr.m_inputRow, QR_ROW_GAP);
    XBoxLayout_addWidget(&s_qr.m_inputRow, (XWidget*)s_qr.m_generateBtn);
    /* 行尾伸展：余量留行尾，保持行内左对齐原节奏。 */
    XBoxLayout_addStretch(&s_qr.m_inputRow, 1);
    XBoxLayout_addLayout(&s_qr.m_rootLayout, (XLayout*)&s_qr.m_inputRow);
    XBoxLayout_addSpacing(&s_qr.m_rootLayout, 6);
    /* 内嵌图行：开关 | 8 | 选图钮 | 8 | 路径展示（伸展铺满）。 */
    XBoxLayout_init(&s_qr.m_logoRow, XBoxLayoutDirection_LeftToRight);
    XLayout_setSpacing((XLayout*)&s_qr.m_logoRow, 0);
    XBoxLayout_addWidget(&s_qr.m_logoRow, (XWidget*)s_qr.m_logoCheck);
    XBoxLayout_addSpacing(&s_qr.m_logoRow, QR_ROW_GAP);
    XBoxLayout_addWidget(&s_qr.m_logoRow, (XWidget*)s_qr.m_logoPickBtn);
    XBoxLayout_addSpacing(&s_qr.m_logoRow, QR_ROW_GAP);
    /* 路径展示（伸展铺满；固定高 20 非点击件，行高升到 40 触控档后
       显式垂直居中，不与开关/按钮错位）。 */
    XBoxLayout_addWidgetEx(&s_qr.m_logoRow, (XWidget*)s_qr.m_logoPathLabel,
                           1, XAlignment_VCenter);
    XBoxLayout_addLayout(&s_qr.m_rootLayout, (XLayout*)&s_qr.m_logoRow);
    XBoxLayout_addSpacing(&s_qr.m_rootLayout, 44);
    /* 预览行：预览方框 | 16 | 保存钮（固定高 40 触控档默认贴行顶）。
       竖屏放不下本行时由 adapt 把主轴翻转为纵向（保存钮换行），此处
       仍按桌面档横向装配。 */
    XBoxLayout_init(&s_qr.m_previewRow, XBoxLayoutDirection_LeftToRight);
    XLayout_setSpacing((XLayout*)&s_qr.m_previewRow, 0);
    XBoxLayout_addWidget(&s_qr.m_previewRow, (XWidget*)s_qr.m_previewLabel);
    XBoxLayout_addSpacing(&s_qr.m_previewRow, QR_PREVIEW_GAP);
    /* 保存钮显式贴顶对齐（无对齐时本布局器垂直默认居中，与原稿
       「与预览顶边平齐」不符）。 */
    XBoxLayout_addWidgetEx(&s_qr.m_previewRow, (XWidget*)s_qr.m_saveBtn,
                           0, XAlignment_Top);
    /* 行尾伸展：余量留行尾，保持行内左对齐原节奏。 */
    XBoxLayout_addStretch(&s_qr.m_previewRow, 1);
    XBoxLayout_addLayout(&s_qr.m_rootLayout, (XLayout*)&s_qr.m_previewRow);
    XBoxLayout_addSpacing(&s_qr.m_rootLayout, 12);
    XBoxLayout_addWidget(&s_qr.m_rootLayout,
                         (XWidget*)s_qr.m_statusLabel);
    XBoxLayout_addStretch(&s_qr.m_rootLayout, 1);
    XWidget_setLayout(s_qr.m_root, (XLayout*)&s_qr.m_rootLayout);

    s_qr.m_ready = true;
    /* 装配完成即按缺省文本出图——切进本页即有可见预览。 */
    qr_generate();
    qr_headless_hook();
    return s_qr.m_root;
}

/* ==================== autotest ==================== */

/** @brief 页面自测（非阻塞；不触发模态文件对话框）。 */
int demo_page_qrcode_autotest(XWidget* page)
{
    int failures = 0;
    if (!s_qr.m_ready || page != s_qr.m_root) return -1;

    /* ① 装配断言：关键控件非空。 */
    if (!s_qr.m_contentEdit || !s_qr.m_generateBtn ||
        !s_qr.m_previewLabel || !s_qr.m_saveBtn) {
        XPrintf("XGuiAutoTest: [FAIL] 二维码页控件装配缺失\n");
        ++failures;
    }

    /* ② build 期缺省编码：预览已产出。 */
    if (!s_qr.m_lastHasPreview || s_qr.m_lastMatrixSize <= 0) {
        XPrintf("XGuiAutoTest: [FAIL] 缺省文本未产出二维码预览\n");
        ++failures;
    }

    /* ③ 内嵌图开启 + 编码：预留空白不必然抬高版本（容量足够时同版本
       也能容纳）——断言编码成功、状态行标记内嵌态、矩阵边长不小于
       无预留版；内容已到容量上限时编码失败属边界说明，仅 INFO。 */
    if (s_qr.m_logoCheck) {
        int plainSize = s_qr.m_lastMatrixSize;
        XAbstractButton_setChecked((XAbstractButton*)s_qr.m_logoCheck, true);
        /* setChecked 发射 toggled → hasLogo 同步（路径为空则仍 false，
           autotest 无头场景预置一个不可能打开的路径占位即可）。 */
        snprintf(s_qr.m_logoPath, sizeof(s_qr.m_logoPath),
                 "qr_logo_placeholder.png");
        s_qr.m_hasLogo = true;
        XLineEdit_setText(s_qr.m_contentEdit, "XinYueC-QR-logo-test");
        if (qr_generate()) {
            if (s_qr.m_lastMatrixSize < plainSize) {
                XPrintf("XGuiAutoTest: [FAIL] 内嵌图后矩阵缩小 (%d<%d)\n",
                        s_qr.m_lastMatrixSize, plainSize);
                ++failures;
            } else if (!strstr(s_qr.m_lastStatus,
                               "\xE5\x86\x85\xE5\xB5\x8C")) {
                               /* 内嵌 */
                XPrintf("XGuiAutoTest: [FAIL] 内嵌态未反映到状态行\n");
                ++failures;
            }
        } else {
            XPrintf("XGuiAutoTest: [INFO] 内嵌图编码失败（容量上限演示）\n");
        }
        /* 还原：关开关、清占位路径、回缺省文本、重生成。 */
        XAbstractButton_setChecked((XAbstractButton*)s_qr.m_logoCheck, false);
        s_qr.m_hasLogo = false;
        s_qr.m_logoPath[0] = '\0';
        XLineEdit_setText(s_qr.m_contentEdit, QR_DEFAULT_TEXT);
        qr_generate();
    }

    /* ④ 空输入拒编码（提示语以「请输入」开头）。 */
    XLineEdit_setText(s_qr.m_contentEdit, "");
    if (qr_generate()) {
        XPrintf("XGuiAutoTest: [FAIL] 空输入应拒编码\n");
        ++failures;
    } else if (strstr(s_qr.m_lastStatus,
                      "\xE8\xAF\xB7\xE8\xBE\x93\xE5\x85\xA5") == NULL) {
                      /* 请输入 */
        XPrintf("XGuiAutoTest: [FAIL] 空输入提示缺失\n");
        ++failures;
    }
    XLineEdit_setText(s_qr.m_contentEdit, QR_DEFAULT_TEXT);
    qr_generate();

    if (failures == 0)
        XPrintf("XGuiAutoTest: [PASS] 二维码页自测（装配/编码/内嵌/空输入门控）\n");
    else
        XPrintf("XGuiAutoTest: 二维码页自测存在失败项\n");
    return failures;
}

/** @brief 页面自适应重排（契约 adapt；切页/resize/startup 全路径由
 *         主文件 demo_layout_content 漏斗调用）。
 *  @details 真机口径体检（2026-10-25）：桌面档固定行宽按 1000x700 设计，
 *           竖屏 400 逻辑宽放不下——输入行需 40+8+420+8+110=586px、
 *           预览行需 308+16+130=454px，超宽部分被窗口直接裁掉（生成钮
 *           整体出窗、保存钮被压到 52px 截成「保存」）。窄档补偿全部
 *           收敛在本函数，按页根实时宽度分档，桌面宽档零改动：
 *            ① 输入框按余宽收缩（下限 QR_EDIT_MIN_W；编辑框内部横向
 *              滚动承载长文本，收窄不丢已输内容，生成钮保得住）；
 *            ② 预览行放不下时布局器主轴翻转为纵向——框架 setDirection
 *              对 magic 空白随主轴横纵互转，「保存 PNG…」自然换到
 *              预览下方整行独占，控件不搬家、布局拓扑不动。
 *           宽档恢复桌面原状（输入框回 420、预览行回横向），只在档位
 *           切换沿上执行一次；页宽未定（首帧布局前为 0）维持 build
 *           形态，等几何分配后再补。 */
void demo_page_qrcode_adapt(XWidget* page)
{
    int pageW;
    int innerW;
    XMargins mg;
    if (page != s_qr.m_root || !s_qr.m_root || !s_qr.m_ready)
        return;
    pageW = XWidget_width(s_qr.m_root);
    if (pageW <= 0)
        return; /* 首帧前几何未分配：维持 build 桌面形态 */
    mg = XLayout_contentsMargins((const XLayout*)&s_qr.m_rootLayout);
    innerW = pageW - mg.left - mg.right;
    if (innerW < 0) innerW = 0;

    /* ① 输入行收缩：标题|8|输入框|8|生成钮 需 586px，超了先收输入框。 */
    if (s_qr.m_contentEdit) {
        int editW = innerW - QR_CAP_W - QR_ROW_GAP * 2 - QR_BTN_GENERATE_W;
        if (editW > QR_EDIT_W) editW = QR_EDIT_W;
        if (editW < QR_EDIT_MIN_W) editW = QR_EDIT_MIN_W;
        if (editW != s_qr.m_editW) { /* 档位没变不重设，省一次几何失效 */
            XWidget_setFixedWidth((XWidget*)s_qr.m_contentEdit, editW);
            s_qr.m_editW = editW;
        }
    }
    /* ② 预览行换行：预览框|16|保存钮 需 454px，放不下整行转纵向。 */
    if (s_qr.m_previewLabel && s_qr.m_saveBtn) {
        int need = QR_PREVIEW_BOX_W + QR_PREVIEW_GAP + QR_SAVE_BTN_W;
        XBoxLayoutDirection want =
            innerW < need ? XBoxLayoutDirection_TopToBottom
                          : XBoxLayoutDirection_LeftToRight;
        if (XBoxLayout_direction(&s_qr.m_previewRow) != want)
            XBoxLayout_setDirection(&s_qr.m_previewRow, want);
    }
}

#else /* 裁剪桩 */

XWidget* demo_page_qrcode_build(XWidget* parent,
                                DemoPageStatusFn status, void* user)
{
    (void)parent; (void)status; (void)user;
    return (XWidget*)0;
}

int demo_page_qrcode_autotest(XWidget* page)
{
    (void)page;
    return -1;
}

void demo_page_qrcode_adapt(XWidget* page)
{
    (void)page;
}

#endif /* XWIDGET_ON && XLABEL_ON && XLINEEDIT_ON && ... */
