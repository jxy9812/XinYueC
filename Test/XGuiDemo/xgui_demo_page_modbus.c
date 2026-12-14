/**
 * @file    xgui_demo_page_modbus.c
 * @brief   XGuiDemo 扩展页：Modbus 主站/从站调试（双页拆分，串口 RTU /
 *          网络 TCP 双通道）。
 * @author  XinYueC 团队
 * @details 契约见 xgui_demo_pages.h（demo_page_modbus_master_build /
 *          demo_page_modbus_slave_build / autotest / adapt）。
 *
 * 页 17 = 主站（Master）：连接参数合并行（通道/服务器或串口/从站地址/单事务）
 *          → 远程 IO 模块适配（输入/输出点数）→ 连接/断开 → 轮询周期 →
 *          状态行 + IO 点位网格（输入只读指示、输出点击翻转写线圈）。
 * 页 18 = 从站（Server）：参数合并行（通道/监听端口/串口/本站地址，串口
 *          项随通道显隐）→ 启动/停止 → **全宽纵向四段式数据区**：
 *          段① DI（标题+点数 SpinBox+按点数重建+DI全开/全关 + 换行灯格）、
 *          段② DO（同构）、段③ IR/HR 两表上下堆叠铺满整宽（行内编辑回车/
 *          失焦提交 XModbusServer_setData2 即时生效+dataWritten 计数），
 *          主站可随即读走，构成端到端联调闭环。
 *          [10-18 二次追加·滚动条纪律] 全页唯一滚动条=页根竖滚区：
 *          DI/DO 灯格放不下换行往下放（对标主站页 IO 网格换行口径，
 *          宿主高=行数×行高随宽度重算）；寄存器表列宽自适应铺满表宽、
 *          16 行全展开；内容超高只出整页右侧一条竖滚条，任何子段无滚动条。
 *          [10-25 竖屏适配] 可用宽 <800（MB_COMPACT_MAX_W）判紧凑档：
 *          「一行并到黑」的工具行翻纵向单列（XBoxLayout_setDirection
 *          公开语义），寄存器表行高/灯格纵距换 40/44 触控口径、值列
 *          表头换短称；桌面 1000x700 稳落宽档、现状零改动。分档入口
 *          =两页 adapt + 各页 fit/syncViewport 收敛链，翻档幂等。
 *
 * 主站「远程 IO 模块」适配语义：把远端从站当作远程 IO 模块——
 *   输入点 = 离散输入（DiscreteInputs，只读轮询显示）；
 *   输出点 = 线圈（Coils，点击翻转 → sendWriteRequest 写单线圈）。
 * 点数 SpinBox 变更即重建点位网格与轮询单元。
 *
 * 裁剪守卫：协议栈依赖 XMODBUS_CORE_ON（Client/Server/RTU/TCP 默认级联），
 * 控件依赖 Widget/Label/ComboBox/LineEdit/PushButton/CheckBox/SpinBox/
 * TableWidget。任一被裁剪时降级为契约桩（build 返回 NULL、autotest 返回
 * -1），主文件可无条件链接。
 *
 * 线程口径：XModbus 全家为 GUI 线程对象（事件驱动非阻塞），与演示页
 * 既有远程客户端页同款——全部信号槽 Direct 连接，无锁。
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>    /* [POLLTRACE] clock_gettime（POSIX 支；标准 C 头，
                      * Windows 侧 struct timespec 由下方 win32 分支绕开）。 */
#include <stdarg.h>  /* [POLLTRACE] va_list（标准 C，全平台）。 */
#if defined(_WIN32)
#include <windows.h> /* [POLLTRACE] GetTickCount64：Windows 单调时钟
                      * 兜底（同 XDeviceUsb_win32.c/XLinkQualityTest.c
                      * 先例；clock_gettime 为 POSIX 专有）。 */
#endif
#include "XGuiConfig.h"
#include "XPrintf.h"
#include "XObject.h"
#include "XWidget.h"
#include "XBoxLayout.h" /* [布局容器化 2026-10-17] 页内排布改盒式布局器管理。 */
#include "XScrollArea.h"
#include "XAbstractScrollArea.h"
#include "XLabel.h"
#include "XCheckBox.h"
#include "XLineEdit.h"
#include "XComboBox.h"
#include "XPushButton.h"
#include "XSpinBox.h"
#include "XTimer.h"
#include "XTableWidget.h"

/* ===== [Qt 对齐迁移 2026-11-03] XTableWidget 文本便捷 helper =====
 * 旧 API XTableWidget_setText/XTableWidget_text 已删除（Qt 无对应物）。
 * Qt 等价写法：item->setText()/item->text()；空格需先创建条目。
 * 此处提供两个文件内 static helper，集中承担「空格自动建条目」这一
 * C 侧便捷语义，避免逐点展开样板代码。 */
#ifndef XTW_TEXT_HELPER_DEFINED
#define XTW_TEXT_HELPER_DEFINED
static void xTwSetTextUtf8(XTableWidget* tbl, int row, int col,
                           const char* utf8)
{
    XTableWidgetItem* item = XTableWidget_item(tbl, row, col);
    if (!item) {
        item = XTableWidgetItem_create_utf8(utf8, XTableWidgetItem_Type);
        if (!item) return;
        XTableWidget_setItem(tbl, row, col, item);
        return;
    }
    XTableWidgetItem_setText_utf8(item, utf8);
}
static const char* xTwTextUtf8(const XTableWidget* tbl, int row, int col)
{
    return XTableWidgetItem_text_toUtf8(XTableWidget_item(tbl, row, col));
}
#endif /* XTW_TEXT_HELPER_DEFINED */

#include "XItemDelegate.h"
#include "XWidget_Protected.h"
#include "XCoreApplication.h" /* paintImage/paintOffset（DI 指示灯自绘）。 */
#include "XSystem.h"
#include "XDateTime.h" /* [POLLTRACE] 统一单调时钟打点（Windows=QPC，POSIX=MONOTONIC）。 */
#include "XAbstractButton.h"
#include "xgui_demo_pages.h"

/* 协议栈头（XModbus 全家）。 */
#include "XModbus_config.h"
#if XMODBUS_CORE_ON && XMODBUS_CLIENT_ON && XMODBUS_SERVER_ON
#include "XModbusClient.h"
#include "XModbusServer.h"
#include "XModbusServer_Protected.h" /* processRequest_base：页自检走真 server
                                      * 的网络读入口（读事件计数链路自检）。 */
#include "XModbusDataUnit.h"
#include "XModbusReply.h"
#if XMODBUS_TCP_ON
#include "XModbusTcpClient.h"
#include "XModbusTcpServer.h"
#endif
#if XMODBUS_RTU_ON
#include "XModbusRtuSerialClient.h"
#include "XModbusRtuSerialServer.h"
#include "XDeviceSerialPort.h"
#include "XSerialPortInfo.h" /* 串口下拉：每次弹出前重枚举本机端口。 */
#include "XFileDescriptor.h" /* [485 长稳诊断] fd 表占用统计（定位定时器 fd 泄漏）。 */
#include "XMemory.h" /* [池耗尽诊断] XMultiPool 全局池占用（Used/Total）。 */
#endif
#define MB_PAGE_ENABLED (XLAYOUT_ON && XLAYOUT_BOX_ON && XWIDGET_ON && \
                         XLABEL_ON && XCOMBOBOX_ON && \
                         XLINEEDIT_ON && XPUSHBUTTON_ON && XCHECKBOX_ON && \
                         XSPINBOX_ON && XTABLEWIDGET_ON)
#else
#define MB_PAGE_ENABLED 0
#endif

#if MB_PAGE_ENABLED

/* ==================== 布局常量 ==================== */
#define MB_ROW_H        24      /* 标准行高。 */

/** @brief 读环境变量并**立刻拷贝**到调用方缓冲区。
 *  @details XSystem_environment 在 Windows 平台返回**共享静态缓冲**
 *           （Drive/windows/Core/XSystem_win32.c:97 的 static char
 *           buffer[1024]）⇒ 连续多次取值时后一次会覆盖前一次，留在
 *           变量里的指针会全部指向最后一次读到的内容。凡是要同时用
 *           多个环境变量，必须逐个「读→立刻拷走」，不能留裸指针。
 *  @param dst  目标缓冲（调用方保证容量足够）
 *  @param cap  dst 容量（含结尾 '\0'）
 *  @param name 环境变量名
 *  @return 取到非空值返回 true（dst 已写入以 '\0' 结尾的副本）
 */
static bool mb_envCopy(char* dst, size_t cap, const char* name)
{
    const char* v;
    size_t n;
    if (!dst || cap == 0) return false;
    dst[0] = '\0';
    v = XSystem_environment(name);
    if (!v || !v[0]) return false;
    n = strlen(v);
    if (n >= cap) n = cap - 1;
    XMemcpy(dst, v, n);
    dst[n] = '\0';
    return true;
}

/* ==================== [POLLTRACE 2026-10-28 诊断] ====================
 * 环境变量 XGUI_DEMO_MB_POLLTRACE=1 开启主站轮询链路追踪：stderr 直写
 * （stdout 块缓冲会让时序证据失真）+ CLOCK_MONOTONIC 单调时间戳。
 * 探针语义：
 *   SEND / RECV(dt)  —— 请求发出与应答完成；dt 为发送→完成的在途时长，
 *                       ≈1.0s 量级即「1s 超时+重试」路径（正常 LAN <50ms）；
 *   SKIP             —— tick 到点但上一请求仍在途被门控跳过；
 *   TICKGAP(gap)     —— 轮询 tick 实际间隔超出设定周期 200ms 以上：
 *                       主循环冻结/时间轮失速在此现形（Modbus 在途
 *                       挂起不影响 tick 节奏，二者互斥可分辨）；
 *   STATE / ERR      —— 设备状态与错误事件（断连重连不再隐形）。 */
static bool mb_pollTraceOn = false;

static double mb_pollTraceNow(void)
{
    /* [打点精度 2026-10-30] 统一走框架单调时钟 XDateTime_currentMSecsSinceEpoch：
     * Windows 侧该源已由 GetTickCount64（**15.625ms 刻度**）改为
     * QueryPerformanceCounter（纳秒分辨率），POSIX 侧是 CLOCK_MONOTONIC。
     * 旧实现直接用 GetTickCount64 打点 ⇒ 测出来的「在途时长」被自身
     * 15.625ms 刻度量化，样本值只能是 0 或 15.625 的整数倍——真机排查
     * 一度据此误判为「链路被 15.625ms 量化」，实为打点工具的假象。 */
    return (double)XDateTime_currentMSecsSinceEpoch() / 1000.0;
}

static double mb_traceLastSendT = 0.0;
static double mb_traceLastTickT = 0.0;

static void mb_pollTrace(const char* fmt, ...)
{
    va_list ap;
    if (!mb_pollTraceOn) return;
    fprintf(stderr, "[MBTRACE %010.3f] ", mb_pollTraceNow());
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}

/* 串口兜底名（枚举失败/下拉为空时用）：按平台给合法形态的默认口名，
 * 避免 Windows 上落下 "/dev/ttyS1" 这种永远打不开的名字。 */
#if defined(_WIN32) || defined(_WIN64)
#define MB_DEFAULT_SERIAL_NAME "COM3"
#else
#define MB_DEFAULT_SERIAL_NAME "/dev/ttyS1"
#endif

/* [竖屏适配 2026-10-25] 400 逻辑宽手机竖屏口径三件套：
 * - MB_COMPACT_MAX_W：可用宽低于此值判「紧凑档」——各工具行翻纵向
 *   单列、可点元素换触控尺寸。宽档最长行（主站参数合并行≈800px）在
 *   800 可用宽以下必被右缘裁掉且无横滚条可救，桌面 1000x700（视口
 *   ~970+）稳落宽档、现状零改动，故分界取 800。
 * - MB_REG_ROW_H_TOUCH：紧凑档寄存器表行高——行内双击编辑是触控
 *   目标，默认 24 远低于 40 逻辑像素的手机触控下限。
 * - MB_CELL_PITCH_H_TOUCH：紧凑档灯格单元纵距（控件实高=纵距-4=40，
 *   达触控下限；桌面维持 22 纵距/18 实高现状）。 */
#define MB_COMPACT_MAX_W        800
#define MB_REG_ROW_H_TOUCH      40
#define MB_CELL_PITCH_H_TOUCH   44

/* 数据面板行容量（DI/DO 各段上限；IR/HR 寄存器表行数）。
 * [10-18 三次追加 2026-10-18] 寄存器个数改可调：MB_SLAVE_REG_ROWS 降格为
 * 「默认行数」，上限 MB_SLAVE_REG_MAX_ROWS=256（每表数量 SpinBox 1..256，
 * 变更走 setValueCount 保值 + setRowCount 同步，见 mb_slaveApplyRegCounts）。 */
#define MB_SLAVE_MAX_POINTS     64
#define MB_SLAVE_REG_ROWS       16
#define MB_SLAVE_REG_MAX_ROWS   256

/* [10-18 二次追加·滚动条纪律] 常量再瘦身：单行灯格滚动壳高
 * （MB_SLAVE_LAMP_ROW_H）、数据区固定段高估算（MB_SLAVE_DATA_CHROME_H）、
 * 表最小可见高（MB_SLAVE_MIN_REG_H）随「滚动壳删除 + 表满高全展开 +
 * 两遍试摆删除」一并作废；只留表最小宽与视口兜底宽两个下限值。 */
/* [实测校正 2026-10-18] 140 → 180：表内除地址/值两列外还有行号列
 * （XTW_HEADER_W=40），140 宽装不下「行号+地址+值」，
 * 值列（行内编辑框）被挤到可视区外（实测表内出横滚条、值列不可见）。 */
#define MB_REG_MIN_COL_W       180   /* 寄存器表最小宽（视口未定时兜底）。 */
#define MB_SLAVE_MIN_AVAIL_W   320   /* 数据区最小可用宽（视口未定时兜底）。 */

/* ==================== DI 指示灯格（圆圈+编号自绘） ==================== */

#if XWIDGET_ON && XLABEL_ON && XPAINTER_ON
XCLASS_DEFINE_BEGING(MbDiLamp)
XCLASS_DEFINE_EXTEND_END(MbDiLamp, XLabel)

/** @brief DI 指示灯单元：左侧圆圈（绿=1 红=0）+ 右侧编号文本。 */
typedef struct MbDiLamp
{
    XLabel m_base;      /**< XLabel 基类；必须是第一个成员。 */
    bool   m_on;        /**< 输入位值（true=绿圈）。 */
    int    m_index;     /**< 点编号（DIoo 文本）。 */
} MbDiLamp;

/** @brief 页内默认字体（对齐 demo_apply_default_font：外挂轮廓家族
 *  优先，回退内置；DI 灯编号用 13px 小字）。 */
static void mb_apply_default_font(XFont* font, int pixelSize)
{
    if (!font) return;
    {
        const XString* exeDir = XCoreApplication_applicationDirPath();
        char fontPath[XFONT_EXTERNAL_FONT_PATH_MAX];
        if (exeDir &&
            snprintf(fontPath, sizeof(fontPath),
                     "%s/../Library/XFont/XFontOutlineCommon",
                     XString_toUtf8(exeDir)) > 0 &&
            strlen(fontPath) < sizeof(fontPath)) {
            XFont_setFamily(font, fontPath);
            XClassDelete((XClass*)exeDir);
            XFont_setPixelSize(font, pixelSize);
            return;
        }
        if (exeDir) XClassDelete((XClass*)exeDir);
        XFont_setPixelSize(font, pixelSize);
    }
}
/** @brief 绘制：底色 + 圆圈 + 编号。 */
static void VMbDiLamp_paintEvent(XWidget* self, XEvent* event)
{
    MbDiLamp* lamp = (MbDiLamp*)self;
    XImage* image;
    XPoint offset;
    XPainter painter;
    XRect rect, circle;
    if (!self || !event || XEvent_type(event) != XEVENT_TYPE_PAINT) return;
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
    XRect_init(&rect, 0, 0, XWidget_width(self), XWidget_height(self));
    /* 圆圈：左侧 14px 直径，垂直居中；绿=1 红=0。
     * [2026-10-13] drawEllipse_2 走 brush 填充+pen 描边管线——必须先
     * setBrush(填充色)/setPen(描边色)，默认 brush=NoBrush 时只描边
     * （截图空心白圈实证）。 */
    {
        float cx = rect.x + 9.0f;
        float cy = rect.y + rect.height / 2.0f;
        uint32_t fill = lamp->m_on ? 0xff2ecc40u : 0xffe03434u;
        XPainter_setBrush(&painter, fill);
        XPainter_setPen(&painter, 0xff202020u);
        XPainter_drawEllipse_2(&painter, cx, cy, 7.0f, 7.0f);
    }
    {
        XFont font;
        XRect trect;
        char text[12];
        snprintf(text, sizeof(text), "DI%02d", lamp->m_index);
        XFont_init(&font);
        mb_apply_default_font(&font, 13);
        XPainter_setFont(&painter, &font);
        XRect_init(&trect, rect.x + 22, rect.y,
                   rect.width - 22, rect.height);
        XPainter_drawTextRect(&painter, &trect,
                              XPAINTER_TEXT_ALIGN_LEFT |
                              XPAINTER_TEXT_ALIGN_VCENTER,
                              text,
                              lamp->m_on ? 0xff2ecc40u : 0xffe0e0e0u);
    }
    XPainter_end(&painter);
    XPainter_deinit(&painter);
}

XVtable* MbDiLamp_class_init(void)
{
    XVTABLE_INIT_DEFAULT(MbDiLamp)
    XVTABLE_INHERIT_XCLASS(XLabel);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VMbDiLamp_paintEvent);
    return XVTABLE_DEFAULT;
}

static void MbDiLamp_init(MbDiLamp* self, XWidget* parent, int index)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XLabel_init(&self->m_base, parent, 0);
    XClassSetVtable(self, MbDiLamp);
    self->m_on = false;
    self->m_index = index;
    XWidget_show((XWidget*)self);
}

/** @brief 置位并重绘（值变化才刷）。 */
static void MbDiLamp_setOn(MbDiLamp* self, bool on)
{
    if (!self || self->m_on == on) return;
    self->m_on = on;
    XWidget_update((XWidget*)self);
}

#endif /* XPAINTER_ON */

/* ==================== 从站自绘开关灯格（可点、无连接门控） ====================
 * [四区同屏 2026-10-18] 从站 DI/DO 复用自绘圆圈画法（照搬 MbDiLamp），但
 * 基类换 XCheckBox——物理上可点，且不挂 MbDoLamp 那道硬编码的
 * `s_mb.device` 连接门控（:415 实读）：需求要求「单机可调」，启动前
 * 点灯即写本地数据区。画法与 MbDiLamp 逐行同款，仅前缀 DI/DO 可变。 */

#if XWIDGET_ON && XCHECKBOX_ON && XABSTRACTBUTTON_ON && XPAINTER_ON
XCLASS_DEFINE_BEGING(MbSwLamp)
XCLASS_DEFINE_EXTEND_END(MbSwLamp, XCheckBox)

/** @brief 从站开关灯格：绿=1 红=0 圆圈 + 「DI/DOoo」编号；单击翻转。 */
typedef struct MbSwLamp
{
    XCheckBox m_base;   /**< XCheckBox 基类（checkable 点击链路）；第一成员。 */
    int    m_index;     /**< 点编号（DIoo/DOoo 文本）。 */
    char   m_prefix[3]; /**< "DI" 或 "DO"（含结尾 NUL）。 */
} MbSwLamp;

/** @brief 绘制：圆圈（checked 绿/未勾红）+ 编号（照搬 MbDiLamp 画法）。
 *  [2026-10-13 坑位复用] drawEllipse_2 走 brush 填充+pen 描边，必须先
 *  setBrush——默认 NoBrush 时只描边（截图空心白圈实证）。 */
static void VMbSwLamp_paintEvent(XWidget* self, XEvent* event)
{
    MbSwLamp* lamp = (MbSwLamp*)self;
    XImage* image;
    XPoint offset;
    XPainter painter;
    XRect rect;
    uint32_t color;
    if (!self || !event || XEvent_type(event) != XEVENT_TYPE_PAINT) return;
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
    XRect_init(&rect, 0, 0, XWidget_width(self), XWidget_height(self));
    color = XCheckBox_isChecked(lamp) ? 0xff2ecc40u : 0xffe03434u;
    {
        float cx = rect.x + 9.0f;
        float cy = rect.y + rect.height / 2.0f;
        XPainter_setBrush(&painter, color);
        XPainter_setPen(&painter, 0xff202020u);
        XPainter_drawEllipse_2(&painter, cx, cy, 7.0f, 7.0f);
    }
    {
        XFont font;
        XRect trect;
        char text[12];
        snprintf(text, sizeof(text), "%s%02d", lamp->m_prefix, lamp->m_index);
        XFont_init(&font);
        mb_apply_default_font(&font, 13);
        XPainter_setFont(&painter, &font);
        XRect_init(&trect, rect.x + 22, rect.y,
                   rect.width - 22, rect.height);
        XPainter_drawTextRect(&painter, &trect,
                              XPAINTER_TEXT_ALIGN_LEFT |
                              XPAINTER_TEXT_ALIGN_VCENTER,
                              text, color);
    }
    XPainter_end(&painter);
    XPainter_deinit(&painter);
}

XVtable* MbSwLamp_class_init(void)
{
    XVTABLE_INIT_DEFAULT(MbSwLamp)
    XVTABLE_INHERIT_XCLASS(XCheckBox);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VMbSwLamp_paintEvent);
    return XVTABLE_DEFAULT;
}

/** @brief 创建并挂父（prefix 传 "DI"/"DO"）。 */
static void MbSwLamp_init(MbSwLamp* self, XWidget* parent, int index,
                          const char* prefix)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XCheckBox_init(&self->m_base, parent, 0);
    XClassSetVtable(self, MbSwLamp);
    self->m_index = index;
    self->m_prefix[0] = prefix ? prefix[0] : 'D';
    self->m_prefix[1] = prefix && prefix[1] ? prefix[1] : 'I';
    self->m_prefix[2] = '\0';
    /* [禁令 D-6 2026-10-18] 此处及全仓任何地方都**不得**对本类调
     * XAbstractButton_setAutoExclusive，也**不得**把灯格加入任何
     * XButtonGroup：64 个灯格是同父兄弟，autoExclusive 一开，
     * setChecked(true) 末尾（XAbstractButton.c:620-621）会把同父全部
     * 已勾兄弟置 false（:328-345），64 格将互相熄灭。当前安全**仅因**
     * XAbstractButton_init 路径未给该位赋真值，属「恰好没踩」。 */
    XWidget_show((XWidget*)self);
}
#endif /* XWIDGET_ON && XCHECKBOX_ON && XABSTRACTBUTTON_ON && XPAINTER_ON */

/* ==================== 主站页状态 ==================== */

typedef struct MbDoLamp MbDoLamp; /* 前向：DO 圆圈控件（定义在状态容器后）。 */

/** @brief 主站通道类型。 */
typedef enum {
    MB_MASTER_TCP = 0,   /* Modbus TCP（网络）。 */
    MB_MASTER_RTU = 1    /* Modbus RTU（串口）。 */
} MbMasterChannel;

/** @brief 主站侧状态容器（单实例静态，页生命周期=进程）。 */
typedef struct MbMaster {
    XWidget*        root;             /* 控件挂载父级（=pageRoot=内容根）。 */
    XWidget*        pageRoot;         /* 内容根（layRoot 宿主；几何由 scroll 承载）。 */
    XScrollArea*    scroll;           /* 整页竖滚区（页宿主内，唯一滚动条）。 */
    XWidget*        pageHost;         /* 页宿主（堆叠条目；resize 铺满 scroll）。 */
    /* [竖屏适配 2026-10-25] 当前档位快照（1=紧凑单列档）：只在档位翻
     * 转那一拍做布局动作（见 mb_masterApplyTier），fit 每拍幂等早退。 */
    int             compact;
    /* [布局容器化 2026-10-17] 页内排布全权移交盒式布局器：页根纵列+
     * 行/列子布局器。子布局经 addLayout 按借用指针挂入父布局器，
     * 对象寿命须覆盖页面生命周期——全部落在本静态容器。 */
    XBoxLayout      layRoot;          /* 页根纵向主布局（表格伸缩贴底）。 */
    XBoxLayout      layParams;        /* 参数合并行（通道/服务器或串口/从站地址/单事务）。 */
    XBoxLayout      layIo;            /* 输入/输出点数行。 */
    XBoxLayout      layPoll;          /* 轮询+连接行。 */
    XBoxLayout      layGridIn;        /* 输入点列（节标题+网格宿主）。 */
    XBoxLayout      layGridOut;       /* 输出点列（标题行+网格宿主）。 */
    XBoxLayout      layGridOutTitle;  /* 输出点标题行（标题+全开/全关）。 */
    XBoxLayout      layGrid;          /* 点位双列行。 */
    XBoxLayout      layIrTitle;       /* IR 段标题行（「输入寄存器 IR」+数量+重建）。 */
    XBoxLayout      layHrTitle;       /* HR 段标题行（同上）。 */
    int             irCount;          /* IR 表当前行数（=地址 0..irCount-1）。 */
    int             hrCount;          /* HR 表当前行数。 */
    XComboBox*      channelCombo;     /* 通道：TCP/串口。 */
    XLabel*         tcpLbl;           /* TCP 行标签（随通道显隐）。 */
    XLineEdit*      tcpAddrEdit;      /* TCP: 服务器地址。 */
    XLineEdit*      tcpPortEdit;      /* TCP: 端口。 */
    XLabel*         serialLbl;        /* 串口行标签（随通道显隐）。 */
    XComboBox*      serialNameCombo;  /* 串口: 设备名（下拉，每次弹出重枚举）。 */
    XComboBox*      serialBaudCombo;  /* 串口: 波特率。 */
    XSpinBox*       unitSpin;         /* 从站地址(1..247)。 */
    XSpinBox*       inCountSpin;      /* 远程 IO 输入点数(0..64)。 */
    XSpinBox*       outCountSpin;     /* 远程 IO 输出点数(0..64)。 */
    XSpinBox*       pollSpin;         /* 轮询周期 ms(10..5000)。 */
    XPushButton*    connectBtn;       /* 连接/断开。 */
    XPushButton*    allOnBtn;         /* 输出全开。 */
    XPushButton*    allOffBtn;        /* 输出全关。 */
    /* 寄存器两表面板（IR/HR 分表，从站同款样式）。 */
    XSpinBox*       irCountSpin;      /* IR 数量(1..16)。 */
    XSpinBox*       hrCountSpin;      /* HR 数量(1..16)。 */
    XLabel*         irStartLbl;       /* IR「起始」标签。 */
    XLabel*         hrStartLbl;       /* HR「起始」标签。 */
    XSpinBox*       irAddrSpin;       /* IR 起始地址(0..65535)。
                                          [2026-10-24 用户需求] 远端寄存器
                                          不总在 0 基——读/写/地址列全链
                                          =起始+行号。 */
    XSpinBox*       hrAddrSpin;       /* HR 起始地址。 */
    XComboBox*      irFmtCombo;       /* IR 值显示格式（16进制/10进制）。 */
    XComboBox*      hrFmtCombo;       /* HR 值显示格式。 */
    int             irHex;            /* IR 当前 1=16进制 0=10进制（默认 16）。 */
    int             hrHex;            /* HR 当前格式。 */
    int             irAddr;           /* IR 当前起始地址（Spin 副本）。 */
    int             hrAddr;           /* HR 当前起始地址。 */
    XTableWidget*   irTable;          /* IR 表（**只读观察面**：[主站 IR
                                          只读 2026-10-29 用户裁定] 输入
                                          寄存器协议上只由 FC4 读，表级
                                          编辑门禁关，双击不进编辑、不弹
                                          键盘、不发 FC6；显示格式随
                                          irFmtCombo）。 */
    XTableWidget*   hrTable;          /* HR 表（值格双击编辑=FC6 写；显示
                                          格式随 hrFmtCombo）。 */
    bool            regSuppress;      /* 回填抑制。 */
    XModbusReply*   regPendingWriteReply;   /* 寄存器写在途。 */
    XLabel*         stateLabel;       /* 状态行。 */
    XLabel*         statLabel;        /* 统计行（请求/错误）。 */
    XWidget*        inGridHost;       /* 输入点网格宿主。 */
    XWidget*        outGridHost;      /* 输出点网格宿主。 */
    /* [布局容器化 2026-10-17] 节标题/栏名引用（build 装配进对应布局行）。 */
    XLabel*         ioLbl;            /* 「远程 IO 模块」节标题。 */
    XLabel*         inLbl;            /* 「输入点」标签。 */
    XLabel*         outLbl;           /* 「输出点」标签。 */
    XLabel*         pollLbl;          /* 「轮询(ms)」标签。 */
    XLabel*         diTitleLbl;       /* 「输入点状态(只读)」标题。 */
    XLabel*         doTitleLbl;       /* 「输出点(点击翻转)」标题。 */
    XLabel*         irTitleLbl;       /* 「输入寄存器 IR」段标题。 */
    XLabel*         hrTitleLbl;       /* 「保持寄存器 HR」段标题。 */
    XPushButton*    applyIrBtn;       /* IR「按点数重建」。 */
    XPushButton*    applyHrBtn;       /* HR「按点数重建」。 */
    /* 引擎对象（通道切换重建）。 */
    XModbusDevice*  device;           /* 当前设备（TcpClient 或 RtuSerialClient）。 */
    XModbusReply*   pendingReply;     /* 在途读请求（finished 后 deleteLater）。 */
    XModbusDataUnit* pollUnit;        /* 轮询单元（DiscreteInputs）。 */
    XModbusDataUnit* coilUnit;        /* 线圈轮询单元（DO 状态回读）。 */
    XModbusDataUnit* irUnit;          /* IR 表轮询单元（0..行数-1，2026-10-24
                                          联调缺口：此前轮询只覆盖位区，寄存
                                          器表仅手动「读」刷新——从站改值主站
                                          表不跟新）。 */
    XModbusDataUnit* hrUnit;          /* HR 表轮询单元（同上）。 */
    int              irUnitCountCache; /* irUnit 建立时行数（变更即重建）。 */
    int              hrUnitCountCache; /* hrUnit 建立时行数。 */
    int              irUnitAddrCache;  /* irUnit 建立时起始地址（同上）。 */
    int              hrUnitAddrCache;  /* hrUnit 建立时起始地址。 */
    int              pollPhase;       /* 轮询相位 0=DI 1=DO 2=IR 3=HR。 */
    int              pollPhaseSent;   /* 在途请求的相位（应答回填分派）。 */
    XCheckBox*       singleTxCheck;    /* 单事务模式多选框（TCP 通道显示）。 */
    bool             singleTxMode;     /* 单事务模式：写不与在途读流水线并发。 */
    bool             coilSyncBack;    /* 回填勾选框时抑制写回环。 */
    XTimer*         pollTimer;        /* 轮询定时器（页根子对象级联析构）。 */
    XTimer*         disconnectTimer;  /* 断开回归联调定时器。 */
    /* 远程 IO 配置副本（重建网格用）。 */
    int             inCount;
    int             outCount;
    /* 点位控件（上限 64）：DI=指示灯格；DO=勾选框（点击翻转写线圈）。 */
    MbDiLamp*       inCells[MB_SLAVE_MAX_POINTS];
    MbDoLamp*       outCells[MB_SLAVE_MAX_POINTS];
    /* 统计。 */
    unsigned        reqCount;
    unsigned        errCount;
    unsigned        timerTick;
    XString*        doAutoList;      /* env 预置的 DO 勾选序列(联调)。 */
    /* [回收机制退役 2026-10-29] 原 retiredReply/retiredWriteReply 回收槽
     * +1s 回收拍整体退役：finished 槽内直接 XObject_deleteLater。安全性
     * 依据（2026-10-29 核验）：①框架环深门控 XDeferredDeleteEvent_
     * shouldDeliver（XEvent.c:430，派发侧 XAbstractEventDispatcher.c:684）
     * 以 loopLevel+scopeLevel 合深比较，仅当当前上下文浅于投递上下文才
     * 兑现——嵌套泵（裸 processEvents，全部位于事件投递链内）继承链上
     * scopeLevel，currentLevel==eventLevel 即拦截，实证探针确认泵内不
     * 兑现、posting 链返回后才兑现；②client 侧 A4 不变式（XModbusRtu
     * SerialClient.c:393/431/715 先摘 m_currentReply 再发 finished，此后
     * 不再解引用）保证 finished 返回后 client 零引用——旧 UAF 实为
     * 「client 超时定时器持在途 Reply」类，已由 ff5f39f3 根修，非环深
     * 门控可治（门控不知晓 client 持引用），本退役场景不属该类。 */
    /* [写让路 2026-10-15] 轮询读在途时到达的写请求暂存于此，待读应答
     * 完成后的空闲槽发出——远程 IO 类单事务从机忙于应答轮询时会丢弃
     * 交叠写帧，主站侧随后走 1s 超时×重试级联（轮询卡数秒+写未应用）。
     * 让路后从机只见串行请求，写必达且不卡。 */
    XModbusDataUnit* deferredWriteUnit; /* 待发写单元（NULL=无）。 */
    /* [连接反馈 2026-10-27] 连接过程/失败提示链：TCP 连接是异步的，
     * 发起≠建立；对方 IP 不通时 socket 在 Connecting 停到内核超时，
     * 库内 errorOccurred 无页面监听=界面零提示、统计冻结。页内状态行
     * 承担实时态，主窗底部状态栏承担 episode 级提醒（failHinted 闸：
     * 自动重连 2s 一轮反复翻态，无闸则状态栏被同文刷屏）。 */
    DemoPageStatusFn statusFn;       /* 主窗状态栏回调（build 传入，此前弃用）。 */
    void*            statusUser;     /* 状态栏回调用户指针。 */
    char             lastHint[128];  /* 状态栏最近推送文本（同文去重）。 */
    bool             failHinted;     /* 本轮故障已推送状态栏（episode 闸）。 */
    bool             everConnected;  /* 已真实建立过（区分首连失败/断线）。 */
    char             lastErr[96];    /* 最近设备错误文本（状态行拼接用）。 */
} MbMaster;

/* ==================== 从站页状态 ==================== */

/** @brief 从站侧状态容器。 */
typedef struct MbSlave {
    XWidget*        root;             /* 控件挂载父级（=pageRoot=内容根）。 */
    XWidget*        pageRoot;         /* 内容根（layRoot 宿主；堆叠几何由 scroll 承载）。 */
    /* [10-18 二次追加·整页竖滚] 返回给页堆叠的页根=scroll（只竖滚），
     * 内容件=内容根（宽随视口、高按内容首选，见 fitScrollContent）。 */
    XScrollArea*    scroll;           /* 整页竖滚区（页堆叠条目，唯一滚动条）。 */
    /* [布局容器化 2026-10-17] 同主站页：行/列布局器落静态容器。 */
    XBoxLayout      layRoot;          /* 内容根纵向主布局。 */
    /* [10-18 用户追加规格④ 参数行合并] 通道/监听端口/串口(随通道显隐)/
     * 本站地址并一行：隐藏控件条目在主轴分配中取 0 宽（isEmpty⇒size=0，
     * XBoxLayout.c:461 + XLayoutItem.c:229），TCP/串口切换行内自折叠。 */
    XBoxLayout      layChannel;       /* 参数合并行（通道/端口/串口/本站地址）。 */
    XBoxLayout      layStart;         /* 启动/状态/统计行（页根上部不动）。 */
    /* [全宽纵向四段式 2026-10-18] 数据区：layData（TopToBottom）直接
     * 平铺六条目——DI 标题行/DI 灯格宿主/DO 标题行/DO 灯格宿主/IR 表/
     * HR 表。两标题行是**未绑控件的子布局**（addLayout 合法）；宿主与
     * 两表是控件条目，不再套「列容器」中间层（每层只有「控件+自己的
     * 布局」一跳，规避 activate 不级联与内层坐标系错位的实测坑）。 */
    XBoxLayout      layData;          /* 数据区纵向主布局（恒纵向，无双档）。 */
    XBoxLayout      layDiTitle;       /* DI 标题行（标题+点数 SpinBox+按点数重建+DI全开/全关）。 */
    XBoxLayout      layDoTitle;       /* DO 标题行（标题+点数 SpinBox+按点数重建+全开/全关）。 */
    XWidget*        dataArea;         /* 数据区容器（页根条目 3）。 */
    XComboBox*      channelCombo;     /* 通道：TCP 监听/串口。 */
    XLabel*         tcpLbl;           /* 监听端口标签（随通道显隐）。 */
    XLineEdit*      tcpPortEdit;      /* TCP: 监听端口。 */
    XLabel*         serialLbl;        /* 串口标签（随通道显隐）。 */
    XComboBox*      serialNameCombo;  /* 串口: 设备名（下拉，每次弹出重枚举）。 */
    XComboBox*      serialBaudCombo;  /* 串口: 波特率。 */
    XSpinBox*       unitSpin;         /* 本站地址(1..247)。 */
    XSpinBox*       inCountSpin;      /* 输入点数。 */
    XSpinBox*       outCountSpin;     /* 输出点数。 */
    XPushButton*    startBtn;         /* 启动/停止。 */
    XLabel*         stateLabel;       /* 状态行。 */
    XLabel*         statLabel;        /* 事件计数行（写事件+读事件并排）。 */
    /* [10-18 用户追加规格⑤] 「按点数重建」拆两枚，分置①②首行紧挨
     * 各自点数 SpinBox；原独立重建行删除。槽分立（sender 不可信契约）
     * 但共用同一实现（重建按两个 SpinBox 全量解算，见 mb_slaveApplyCounts）。 */
    XPushButton*    applyDiBtn;       /* 段①「按点数重建(输入)」。 */
    XPushButton*    applyDoBtn;       /* 段②「按点数重建(输出)」。 */
    XPushButton*    applyIrBtn;       /* 段③「按点数重建」(IR) [10-19]。 */
    XPushButton*    applyHrBtn;       /* 段④「按点数重建」(HR) [10-19]。 */
    XPushButton*    diAllOnBtn;       /* DI 全开（本地批量置 DiscreteInputs）。 */
    XPushButton*    diAllOffBtn;      /* DI 全关。 */
    XPushButton*    allOnBtn;         /* DO 全开。 */
    XPushButton*    allOffBtn;        /* DO 全关。 */
    /* 灯格区：DI/DO 各一块裸宿主直接作 layData 控件条目（滚动壳随
     * [10-18 二次追加] 删除），灯格按「可见列数」换行铺进宿主（C7：
     * 裸 XWidget 在布局里 sizeHint 回落 0 ⇒ 定尺+显式 sizeHint 双落）。 */
    XWidget*        diGridHost;       /* DI 换行灯格宿主（宽=列数×单元宽）。 */
    XWidget*        doGridHost;       /* DO 换行灯格宿主（高=行数×单元高）。 */
    MbSwLamp*       diCells[MB_SLAVE_MAX_POINTS];  /* DI 灯格。 */
    MbSwLamp*       doCells[MB_SLAVE_MAX_POINTS];  /* DO 灯格。 */
    /* 寄存器区：IR/HR 两张常驻表，各 2 列 × 16 行，值列常驻 XLineEdit
     * （一次挂载、从不叠加 ⇒ editingFinished 的 sender 恒等于该框自身，
     * 槽内按 sender 指针反查行号可靠）。 */
    /* [10-18 三次追加 2026-10-18] 寄存器区按线圈段同款布局重做：每表一条
     * 段标题行（未绑控件的子布局，addLayout 合法——与 layDiTitle/layDoTitle
     * 同款、同坑位规避）+ 数量 SpinBox（1..256，变更走
     * mb_slaveApplyRegCounts：setValueCount 保值 + setRowCount 同步）。 */
    XBoxLayout      layIrTitle;       /* IR 段标题行（「输入寄存器 IR」+数量）。 */
    XBoxLayout      layHrTitle;       /* HR 段标题行（「保持寄存器 HR」+数量）。 */
    XLabel*         irTitleLbl;       /* IR 段标题（autotest 纵向次序断言用）。 */
    XLabel*         hrTitleLbl;       /* HR 段标题（同上）。 */
    XSpinBox*       irCountSpin;      /* IR 数量(1..256)。 */
    XSpinBox*       hrCountSpin;      /* HR 数量(1..256)。 */
    XComboBox*      irFmtCombo;       /* IR 值显示格式（16进制/10进制）。 */
    XComboBox*      hrFmtCombo;       /* HR 值显示格式。 */
    int             irHex;            /* IR 当前 1=16进制 0=10进制（默认 10）。 */
    int             hrHex;            /* HR 当前格式。 */
    int             irCount;          /* IR 当前生效行数（Spin 变更的副本）。 */
    int             hrCount;          /* HR 当前生效行数（同上）。 */
    XTableWidget*   irTable;          /* 输入寄存器表。 */
    XTableWidget*   hrTable;          /* 保持寄存器表。 */
    /* [10-19 框架编辑器迁移] 行观察态皆纯文本 item，常驻编辑框行数组
     * （irRows/hrRows）退役——编辑由框架委托编辑器承载（表级
     * setItemsEditable），提交落库走 cellChanged 桥（见
     * mb_slaveRegCellChangedAt）。 */
    /* 视口快照（幂等门控用；壳宽预算 ioBudgetW 随滚动壳删除）。 */
    int             gridCols;         /* 灯格可见列数 = 段宽/单元宽（宽度驱动）。 */
    /* [竖屏适配 2026-10-25] 当前档位快照（可用宽<MB_COMPACT_MAX_W=1）：
     * 翻档那一拍统一换 行方向/表行高/灯格纵距（见 mb_slaveSyncViewport）。 */
    int             compact;
    int             gridPts;          /* 上次重建时的 max(点数)，点数变化触发重建。 */
    /* 引擎对象（常驻：停止只断连不销毁 ⇒ 停止期间仍可单机调点位）。 */
    XModbusServer*  server;           /* TcpServer 或 RtuSerialServer。 */
    bool            listening;        /* 监听中（与 server 存在解耦）。 */
    /* [死链巡检下沉 2026-10-29] CLOSE-WAIT/半开死链巡检由框架
     * XModbusTcpServer 内置（1s 定时器 + sweepDeadClients API），原页内
     * reapTimer 退役。 */
    /* 数据表类型键。 */
    XModbusRegisterType inEnum, outEnum, irEnum, hrEnum;
    /* [保值 2026-10-18] 四张数据单元的缓存指针。map 只在 server 建好时
     * 挂一次；「按点数重建」/再次启动只调 setValueCount 改容量，**不再
     * 重建 map**——重建会把 map 里已有的值全部丢掉（实测：本地已点亮的
     * DO00/DO03/DI01 在按「按点数重建」后全退回红）。换通道销毁 server
     * 时一并置 NULL。[16点读回根修 2026-10-19] DI/DO 位单元首建即满容
     * 量 64 且不再 resize（位类型运行态扩容不生效，见 rebuildMap 注释）；
     * IR/HR 仍走 setValueCount（寄存器路径实测正常）。 */
    XModbusDataUnit*   unitIn;          /* DiscreteInputs 单元（64 位满容量）。 */
    XModbusDataUnit*   unitCoil;        /* Coils 单元（64 位满容量）。 */
    XModbusDataUnit*   unitIr;          /* InputRegisters 单元。 */
    XModbusDataUnit*   unitHr;          /* HoldingRegisters 单元。 */
    /* 数据区副本（重挂/重建灯格用）。 */
    int             inCount;
    int             outCount;
    unsigned        writeEvents;      /* dataWritten 事件计数（网络写）。 */
    unsigned        readEvents;       /* dataRead 事件计数（网络读）[10-30]。
                                      * 口径=主站读请求成功取数次数（FC01/02/
                                      * 03/04）；本地回显读走 data2 不经该
                                      * 路径，不计入（与写事件同口径，防幽灵
                                      * 计数——见 mb_slaveOnDataRead 注释）。 */
    /* [四区同屏 2026-10-18] 三个抑制标志——定性不同，勿混：
     *  - localWriteSuppress：**必需**。VXModbusServer_writeData 尾部
     *    无条件发 dataWritten（XModbusServer.c:942），本端 setData2 若不
     *    抑制即回环震荡（点灯→dataWritten→回填→toggled→再写）。
     *  - bitEchoSuppress / regEchoSuppress：**防御性冗余，非必需**。
     *    灯格侧有 setChecked 同值早退不 emit（XAbstractButton.c:597-601）
     *    + 槽内差量判断必然早退；编辑框侧程序化 setText 根本不发
     *    editingFinished（发射点仅 XLineControl.c:3611 Return 与
     *    XLineEdit.c:1166 focus-out）。保留仅为双保险，防后人误删。 */
    int             localWriteSuppress;
    int             bitEchoSuppress;
    int             regEchoSuppress;
} MbSlave;

static MbMaster s_mb;
static MbSlave  s_mbSlave;

/* ==================== DO 输出圆圈（可点击翻转+连接门控） ==================== */

#if XWIDGET_ON && XABSTRACTBUTTON_ON && XPAINTER_ON
XCLASS_DEFINE_BEGING(MbDoLamp)
XCLASS_DEFINE_EXTEND_END(MbDoLamp, XCheckBox)

/** @brief DO 输出圆圈：绿=1 红=0 灰=未连接；单击翻转（checkable）。 */
typedef struct MbDoLamp
{
    XCheckBox m_base;        /**< XCheckBox 基类（点击/翻转链路已验证）；第一成员。 */
    int    m_index;          /**< 点编号。 */
} MbDoLamp;

/** @brief 绘制：圆圈（连接时绿/红随 checked；未连接灰）+ 编号。 */
static void VMbDoLamp_paintEvent(XWidget* self, XEvent* event)
{
    MbDoLamp* lamp = (MbDoLamp*)self;
    XImage* image;
    XPoint offset;
    XPainter painter;
    XRect rect;
    uint32_t color;
    bool connected;
    if (!self || !event || XEvent_type(event) != XEVENT_TYPE_PAINT) return;
    image = XWidget_paintImage(self);
    if (!image) return;
    connected = s_mb.device != NULL;
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) {
        XPainter_deinit(&painter);
        return;
    }
    offset = XWidget_paintOffset(self);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
    XRect_init(&rect, 0, 0, XWidget_width(self), XWidget_height(self));
    color = !connected ? 0xff9a9a9au
            : (XCheckBox_isChecked(lamp) ? 0xff2ecc40u : 0xffe03434u);
    {
        float cx = rect.x + 9.0f;
        float cy = rect.y + rect.height / 2.0f;
        uint32_t fill = !connected ? 0xffb8b8b8u : color;
        XPainter_setBrush(&painter, fill);
        XPainter_setPen(&painter, 0xff202020u);
        XPainter_drawEllipse_2(&painter, cx, cy, 7.0f, 7.0f);
    }
    {
        XFont font;
        XRect trect;
        char text[12];
        snprintf(text, sizeof(text), "DO%02d", lamp->m_index);
        XFont_init(&font);
        mb_apply_default_font(&font, 13);
        XPainter_setFont(&painter, &font);
        XRect_init(&trect, rect.x + 22, rect.y,
                   rect.width - 22, rect.height);
        XPainter_drawTextRect(&painter, &trect,
                              XPAINTER_TEXT_ALIGN_LEFT |
                              XPAINTER_TEXT_ALIGN_VCENTER,
                              text, color);
    }
    XPainter_end(&painter);
    XPainter_deinit(&painter);
}

XVtable* MbDoLamp_class_init(void)
{
    XVTABLE_INIT_DEFAULT(MbDoLamp)
    XVTABLE_INHERIT_XCLASS(XCheckBox);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VMbDoLamp_paintEvent);
    return XVTABLE_DEFAULT;
}

static void MbDoLamp_init(MbDoLamp* self, XWidget* parent, int index)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XCheckBox_init(&self->m_base, parent, 0);
    XClassSetVtable(self, MbDoLamp);
    self->m_index = index;
    XWidget_show((XWidget*)self);
}
#endif /* XABSTRACTBUTTON_ON */



/* ==================== 工具 ==================== */

/** @brief 构建一行标签（统一 13px 参数行小字；标题/栏名调用点覆盖字号）。
 *  [布局容器化 2026-10-17] 手写坐标改固定尺寸：定宽 w、定高 22，
 *  摆位交由调用点的盒式布局行按序分配。 */
static void mb_buildLabel(XWidget* parent, const char* text, int w,
                          XLabel** out)
{
    XLabel* label = XLabel_create(parent, 0);
    if (label) {
        XLabel_setText_2(label, text);
        /* [2026-10-13 重叠根修] 参数行标签统一 13px 小字：默认 16px 下
         * 3~4 字标签实际渲染宽超预留列宽，文本右缘压进同行输入框。
         * [对比度 2026-10-27 视觉走查 P3-C] 字段标签是**正文级信息**，文字
         * 色必须用正文语义角色：Qt Fusion 的 Dark(159)/Mid(184) 是
         * background.darker() 出来的**装饰色**（边框/分隔线用），当文字
         * 色在白底上只有 ~2:1 对比度（不可读）。此处改 Text(黑，21:1)。
         * 弱化层次靠字号/留白，不靠把文字刷成装饰色。 */
        XWidget_setForegroundRole((XWidget*)label, XPaletteColorRole_Text);
        XLabel_setTextPixelSize(label, 13);
        XWidget_setFixedWidth((XWidget*)label, w);
        XWidget_setFixedHeight((XWidget*)label, 22);
        XWidget_show((XWidget*)label);
    }
    if (out) *out = label;
}

/** @brief 通道下拉（TCP 网络 / 串口 RTU）。 */
static XComboBox* mb_buildChannelCombo(XWidget* parent, int w)
{
    XComboBox* combo = XComboBox_create(parent, 0);
    if (combo) {
        XComboBox_addItem_2(combo,
                "TCP \xE7\xBD\x91\xE7\xBB\x9C");      /* TCP 网络 */
        XComboBox_addItem_2(combo,
                "\xE4\xB8\xB2\xE5\x8F\xA3 RTU");      /* 串口 RTU */
        XComboBox_setCurrentIndex(combo, 0);
        XWidget_setFixedWidth((XWidget*)combo, w);
        XWidget_setFixedHeight((XWidget*)combo, 24);
        XWidget_show((XWidget*)combo);
    }
    return combo;
}

/** @brief 波特率下拉（默认 9600）。 */
static XComboBox* mb_buildBaudCombo(XWidget* parent, int w)
{
    static const char* const kBauds[] = {
        "1200", "2400", "4800", "9600", "19200", "38400", "57600", "115200"
    };
    XComboBox* combo = XComboBox_create(parent, 0);
    int i;
    if (!combo) return NULL;
    for (i = 0; i < (int)(sizeof(kBauds) / sizeof(kBauds[0])); ++i)
        XComboBox_addItem_2(combo, kBauds[i]);
    XComboBox_setCurrentIndex(combo, 3); /* 9600。 */
    XWidget_setFixedWidth((XWidget*)combo, w);
    XWidget_setFixedHeight((XWidget*)combo, 24);
    XWidget_show((XWidget*)combo);
    return combo;
}

/** @brief 读波特率下拉当前值（XString 自带 toInt 解析，base=10）。
 *  [波特率不生效根修 2026-10-29] 原实现把 XComboBox_currentText 返回的
 *  XString* 对象指针直接喂 atoi——XString 首成员是容器基类（vtable 指针），
 *  按字符串解析恒败返回 0 ⇒ 走 9600 兜底，下拉/环境变量选什么波特率都不
 *  生效（485 战役 §7 板端从站 115200 打不开的真根因：日志用 currentText_2
 *  打出 115200，实际 open 用的却是兜底 9600）。顺手补 currentText 新建
 *  副本的删除（原实现每读一次漏一个 XString）。 */
static int mb_parseBaudCombo(XComboBox* combo)
{
    XString* text;
    int baud;
    if (!combo) return 0;
    text = XComboBox_currentText(combo);
    baud = text ? XString_toInt(text, NULL, 10) : 0;
    if (text) XClassDelete((XClass*)text);
    return baud;
}

/* ==================== 串口名下拉（每次弹出前重枚举） ==================== */

/** @details 设备名原为手输 XLineEdit；串口可用集合随插拔/占用动态变化，
 *           改下拉后每次**打开下拉前**重读 XSerialPortInfo_availablePorts()
 *           （Qt 惯例：QComboBox 子类重载 showPopup/或 popupShown 前 populate）。
 *           本框架 XComboBox 无 showPopup 虚槽，弹层唯一入口是左键按下
 *           （键盘仅上下改索引不弹层），故子类重载 mousePressEvent：左键
 *           按下且弹层未开 → 先重枚举再交基类弹出。 */
#if XMODBUS_RTU_ON
XCLASS_DEFINE_BEGING(MbSerialCombo)
XCLASS_DEFINE_EXTEND_END(MbSerialCombo, XComboBox)

typedef struct MbSerialCombo
{
    XComboBox m_base; /**< XComboBox 基类；必须是第一个成员。 */
} MbSerialCombo;

/** @brief 释放 XSerialPortInfo_availablePorts() 返回的列表（元素逐个释放）。 */
static void mb_serialPortInfoListFree(XSerialPortInfoList* list)
{
    size_t count;
    size_t i;
    if (!list) return;
    count = XVector_size_base((const XContainer*)list);
    for (i = 0; i < count; ++i) {
        XSerialPortInfo** slot =
            (XSerialPortInfo**)XVector_at_base(list, (int64_t)i);
        if (slot && *slot) XClassDelete(*slot);
    }
    XClassDelete(list);
}

/** @brief 重枚举本机串口并重建条目；保持原选择（仍在则选回，否则选首项）。
 *  @details 枚举失败（NULL）保留既有条目不动（宁可不刷新也不清空）；
 *           枚举成功但为空列表时补一条当前文本兜底（旧默认 /dev/ttyS1
 *           亦由此保留），避免组合框变空、连接参数读成空串。 */
static void mb_serialComboRefresh(XComboBox* combo)
{
    XSerialPortInfoList* list;
    XString* keep;
    const char* keepText;
    size_t count;
    size_t i;
    int idx;
    if (!combo) return;
    keep = XComboBox_currentText(combo); /* 自身副本，重填后可安全读取。 */
    keepText = keep ? XString_toUtf8(keep) : "";
    list = XSerialPortInfo_availablePorts();
    if (!list) {
        if (keep) XClassDelete(keep);
        return;
    }
    XComboBox_clear(combo);
    count = XVector_size_base((const XContainer*)list);
    for (i = 0; i < count; ++i) {
        XSerialPortInfo** slot =
            (XSerialPortInfo**)XVector_at_base(list, (int64_t)i);
        XSerialPortInfo* info = slot ? *slot : NULL;
        const XString* name;
        if (!info) continue;
        name = XSerialPortInfo_portName(info);
        if (name && XString_toUtf8(name) && XString_toUtf8(name)[0])
            XComboBox_addItem_2(combo, XString_toUtf8(name));
    }
    mb_serialPortInfoListFree(list);
    idx = (keepText && keepText[0])
              ? XComboBox_findText_2(combo, keepText) : -1;
    if (XComboBox_count(combo) <= 0)
        XComboBox_addItem_2(combo,
                            (keepText && keepText[0]) ? keepText
                                                      : MB_DEFAULT_SERIAL_NAME);
    if (idx < 0 && XComboBox_count(combo) > 0) idx = 0;
    XComboBox_setCurrentIndex(combo, idx);
    if (keep) XClassDelete(keep);
}

/** @brief 左键按下：弹层将开未开时先重枚举（收起方向不刷）。 */
static void VMbSerialCombo_mousePressEvent(XWidget* self, XEvent* event)
{
    MbSerialCombo* combo = (MbSerialCombo*)self;
    if (combo && event &&
        XEvent_type(event) == XEVENT_TYPE_MOUSE_BUTTON_PRESS &&
        XMouseEvent_button((XMouseEvent*)event) == XMouseButton_LeftButton &&
        !combo->m_base.m_popupVisible)
        mb_serialComboRefresh(&combo->m_base);
    XClass_Parent(XComboBox, EXWidget_MousePressEvent,
                  XWidgetEventSlot)(self, event);
}

XVtable* MbSerialCombo_class_init(void)
{
    XVTABLE_INIT_DEFAULT(MbSerialCombo)
    XVTABLE_INHERIT_XCLASS(XComboBox);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VMbSerialCombo_mousePressEvent);
    return XVTABLE_DEFAULT;
}

/** @brief 构建串口名下拉（含首轮枚举；初始项取当前可用串口）。 */
static XComboBox* mb_buildSerialCombo(XWidget* parent, int w)
{
    MbSerialCombo* combo = (MbSerialCombo*)XMalloc_System(
        sizeof(MbSerialCombo));
    if (!combo) return NULL;
    XMemset(combo, 0, sizeof(*combo));
    XComboBox_init(&combo->m_base, parent, 0);
    XClassSetVtable(combo, MbSerialCombo);
    XWidget_setFixedWidth((XWidget*)combo, w);
    XWidget_setFixedHeight((XWidget*)combo, 24);
    XWidget_show((XWidget*)combo);
    mb_serialComboRefresh(&combo->m_base); /* 首轮枚举（内置兜底默认名）。 */
    if (XComboBox_count(&combo->m_base) <= 0) {
        /* 首轮枚举失败/无串口：留默认名占位（连接侧同口径兜底）。 */
        XComboBox_addItem_2(&combo->m_base, MB_DEFAULT_SERIAL_NAME);
        XComboBox_setCurrentIndex(&combo->m_base, 0);
    }
    return &combo->m_base;
}

/** @brief 把串口下拉切到指定端口名（不在列表里则补一条再选中）。
 *  @details 供 env 注入端口名：485 口往往不是枚举首项（PC 侧可能枚举
 *           出 COM1/BIOS 口，真正接 485 转换器的是 CH343 的 COM17）。 */
static void mb_serialComboSelect(XComboBox* combo, const char* name)
{
    int idx;
    if (!combo || !name || !name[0]) return;
    idx = XComboBox_findText_2(combo, name);
    if (idx < 0) {
        XComboBox_addItem_2(combo, name);
        idx = XComboBox_count(combo) - 1;
    }
    XComboBox_setCurrentIndex(combo, idx);
}
#endif /* XMODBUS_RTU_ON */

static XSpinBox* mb_buildSpin(XWidget* parent, int w,
                              int min, int max, int val)
{
    XSpinBox* spin = XSpinBox_create(parent, 0);
    if (spin) {
        XSpinBox_setRange(spin, min, max);
        XSpinBox_setValue(spin, val);
        XWidget_setFixedWidth((XWidget*)spin, w);
        XWidget_setFixedHeight((XWidget*)spin, 24);
        XWidget_show((XWidget*)spin);
    }
    return spin;
}

/* ================================================================
 * 页 17：主站（Master）
 * ================================================================ */

#define MB_GRID_X0     8      /* 网格起点(栏内)。 */
#define MB_CELL_W      68
#define MB_CELL_H      22
#define MB_GRID_COLS   5

static void mb_masterOnReply(XObject* sender, XVarList* args);
static void mb_masterPollTimerCb(void* userData, XTimerData* timer);
/** @brief 轮询周期输入变化：即时改写运行中定时器周期（下一拍生效）。 */
static void mb_masterPollPeriodSlot(XObject* sender, XVarList* args);
/* [四区同屏 2026-10-18] 本页所有「带索引/方向」的信号槽一律**按索引硬编
 *  码**（sender 在本框架派发时不可信，见 mb_slaveSetBitFromArgs 注释），
 *  不再做 sender 指针反查。 */

static void mb_masterStateSlot(XObject* sender, XVarList* args);
/* [连接反馈 2026-10-27] 设备错误槽：连接失败/通信错误此前库内记账后
 * 无人监听（errorOccurred 未挂接=界面零提示），现挂接上屏+状态栏。 */
static void mb_masterErrorSlot(XObject* sender, XVarList* args);
static void mb_masterRefreshStats(void);
static bool mb_masterReapEarlyFinished(XModbusReply* reply);
static void mb_masterWriteCoil(int index, bool on);
static void mb_masterDoAutoSlot(void* userData, XTimerData* timer);
static void mb_masterWriteReplyDone(XObject* sender, XVarList* args);
static void mb_masterDisconnectAutoSlot(void* userData, XTimerData* timer);
static void mb_masterRegReplyDone(XObject* sender, XVarList* args);
/* [2026-10-24 两表布局] 寄存器界面改从站同款 IR/HR 两张表（对齐样式）
 * ：原「类型/起始/数量/读」单表+列组自适应机器整建制退役——两区常驻
 * 常刷（轮询 DI→DO→IR→HR 四相），不存在选错监视档的问题。cellChanged
 * 桥槽（IR/HR 各一枚）→核心槽：值列 16 进制解析→FC6 写（单事务写让
 * 路同前）→"0x%04X" 规范化差量回写；地址列防误改回写（地址=行号 0 基
 * ，与从站表口径一致）。regSuppress（回填/扩容挂载/规范化回写）置位
 * 期间早退断环。 */
static void mb_masterIrCellChanged(XObject* receiver, XVarList* args);
static void mb_masterHrCellChanged(XObject* receiver, XVarList* args);
static void mb_masterRegCellChangedAt(XModbusRegisterType type, int row,
                                      int col);
static void mb_masterIrCountSlot(XObject* sender, XVarList* args);
static void mb_masterHrCountSlot(XObject* sender, XVarList* args);
static void mb_masterIrFmtSlot(XObject* sender, XVarList* args);
static void mb_masterHrFmtSlot(XObject* sender, XVarList* args);
static void mb_masterIrAddrSlot(XObject* sender, XVarList* args);
static void mb_masterHrAddrSlot(XObject* sender, XVarList* args);
static void mb_masterRewriteAddrCol(XTableWidget* tbl, int start);
static void mb_masterSetRegCfgEnabled(bool on);
static void mb_slaveMountRegRow(XTableWidget* tbl, int i, int hex);
static void mb_masterRegSyncViewport(void);
static void mb_masterApplyTier(int availW);
static void mb_masterSingleTxSlot(XObject* sender, XVarList* args);

/* ==================== 寄存器值显示格式（10/16 进制，两页共用） ====================
 * [2026-10-24 用户需求] 表格值显示方式可设：16进制/10进制。存储恒
 * uint16，切换只影响 显示格式/编辑解析/规范化回写 三个面；两页各一
 * 枚段内下拉（IR/HR 独立），默认主站 16 进制、从站 10 进制（沿用各自
 * 原行为）。 */

/** @brief 值 → 当前格式文本（hex: "0x%04X"；dec: "%u"）。 */
static void mb_regFormatText(char* buf, size_t cap, uint16_t v, int hex)
{
    if (hex) snprintf(buf, cap, "0x%04X", v);
    else snprintf(buf, cap, "%u", (unsigned)v);
}

/** @brief 文本 → 值（按当前格式解析；dec 模式容忍 0x 前缀——用户在
 *  10 进制档粘进 16 进制串时按 16 进制收，比静默截断成 0 温和）。 */
static long mb_regParseText(const char* text, int hex)
{
    if (!text || !text[0]) return 0;
    if (!hex && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
        return strtol(text, NULL, 16);
    return strtol(text, NULL, hex ? 16 : 10);
}

/* ==================== 竖屏紧凑档（双页共用） ====================
 * [实测口径 2026-10-25] 400 宽竖屏下所有「一行并到黑」的工具行（主站
 * 参数行/IR·HR 标题行/从站通道行/DI·DO 标题行）横排总宽 500~800px，
 * 全部超宽被裁且全页无横滚条——唯一出路是按可用宽分档：紧凑档把行
 * 方向翻成 TopToBottom（单列左对齐；setDirection 是框架公开支持的
 * 翻转，addSpacing/addStretch 的空白条目自动横纵互换），可点元素同
 * 步放大到触控下限。宽档（桌面 1000x700）走原路径，观感不变。 */

/** @brief 灯格单元纵距：紧凑档 44（控件实高 40 达触控下限），宽档维持
 *  22 的桌面现状。 */
static int mb_cellPitchH(int compact)
{
    return compact ? MB_CELL_PITCH_H_TOUCH : MB_CELL_H;
}

/** @brief 寄存器表行高：紧凑档 40（值格双击编辑=触控目标），宽档 24。 */
static int mb_regRowH(int compact)
{
    return compact ? MB_REG_ROW_H_TOUCH : MB_ROW_H;
}

/* 寄存器表头文案：紧凑档值列宽只有 ~170px，全称「值(双击编辑/回车
 * 生效)」实测末尾右括号被裁，缩为短称；宽档维持全称（桌面现状）。 */
static const char* const kMbRegHeadWide[2] = {
    "\xE5\x9C\xB0\xE5\x9D\x80",             /* 地址 */
    "\xE5\x80\xBC(\xE5\x8F\x8C\xE5\x87\xBB\xE7\xBC\x96\xE8\xBE\x91/"
    "\xE5\x9B\x9E\xE8\xBD\xA6\xE7\x94\x9F\xE6\x95\x88)" /* 值(双击编辑/回车生效) */
};
static const char* const kMbRegHeadCompact[2] = {
    "\xE5\x9C\xB0\xE5\x9D\x80",             /* 地址 */
    "\xE5\x80\xBC(\xE5\x8F\x8C\xE5\x87\xBB\xE7\xBC\x96\xE8\xBE\x91)" /* 值(双击编辑) */
};
/* [主站 IR 只读 2026-10-29] 只读表的值列表头：不得再出现「双击编辑」
 * 字样（主站输入寄存器只由 FC4 回读，双击不进编辑）。 */
static const char* const kMbRegHeadReadOnly[2] = {
    "\xE5\x9C\xB0\xE5\x9D\x80",             /* 地址 */
    "\xE5\x80\xBC"                          /* 值 */
};

/** @brief 两张寄存器表按档位套行高与表头（仅在档位翻转那一拍调用；
 *  行高变更后表满高由各页 sync 路径读实际行高重算，无需在此定尺）。
 *  表头按该表自身编辑门禁选文案：只读表（主站 IR）恒用「值」，
 *  可写表按档位用全称/短称。 */
static void mb_regTablesApplyTier(XTableWidget* irTbl, XTableWidget* hrTbl,
                                  int compact)
{
    XTableWidget* tabs[2];
    int i;
    tabs[0] = irTbl;
    tabs[1] = hrTbl;
    for (i = 0; i < 2; ++i) {
        XTableWidget* tbl = tabs[i];
        const char* const* heads;
        if (!tbl) continue;
        XTableView_setRowHeight(&tbl->m_base, 0, mb_regRowH(compact));
        /* 只读表恒用无「双击编辑」字样的文案（主站 IR）。 */
        if (!XAbstractItemView_itemsEditable(&tbl->m_base.m_base))
            heads = kMbRegHeadReadOnly;
        else
            heads = compact ? kMbRegHeadCompact : kMbRegHeadWide;
        XTableWidget_setHorizontalHeaderLabels(tbl, heads, 2);
    }
}

/** @brief 寄存器表按点数扩缩（IR/HR 共用核心）：行数=SpinBox 现值，
 *  扩容补行（地址列只读 flags+值 "0"，与从站挂载同款）、缩容保值——
 *  回读 Fill 只填 0..行数-1，缩回后旧值仍在。抑制期防挂载/行数变化
 *  触发的 cellChanged 回环。 */
static void mb_masterRegApplyCount(XTableWidget* tbl, XSpinBox* spin,
                                   int* curCount, int hex)
{
    int n;
    int i;
    if (!tbl || !spin || !curCount) return;
    n = XSpinBox_value(spin);
    if (n < 0) n = 0;   /* [2026-10-28 数量可归零] 0 行合法（相位跳过）。 */
    if (n > MB_SLAVE_REG_MAX_ROWS) n = MB_SLAVE_REG_MAX_ROWS;
    s_mb.regSuppress = 1;
    XTableWidget_setRowCount(tbl, n);
    for (i = 0; i < n; ++i)
        if (!XTableWidget_item(tbl, i, 0))
            mb_slaveMountRegRow(tbl, i, hex);
    s_mb.regSuppress = 0;
    *curCount = n;
}

/** @brief 显示格式切换重排：逐行按**旧格式**解析现文本、新格式回写
 *  （regSuppress 包全程断 cellChanged 环；值未变不发网络写）。 */
static void mb_masterRegReformat(XTableWidget* tbl, int oldHex, int newHex)
{
    int rows;
    int i;
    char buf[16];
    if (!tbl || oldHex == newHex) return;
    rows = XTableWidget_rowCount(tbl);
    s_mb.regSuppress = true;
    for (i = 0; i < rows; ++i) {
        const char* text = xTwTextUtf8(tbl, i, 1);
        long v = mb_regParseText(text, oldHex);
        if (v < 0) v = 0;
        if (v > 0xFFFF) v = 0xFFFF;
        mb_regFormatText(buf, sizeof(buf), (uint16_t)v, newHex);
        if (!text || strcmp(text, buf) != 0)
            xTwSetTextUtf8(tbl, i, 1, buf);
    }
    s_mb.regSuppress = false;
}

/* 数量 SpinBox/按点数重建共用槽（IR/HR 各一枚； SpinBox 即时生效，
 * 按钮=显式触发点，与从站寄存器段同款交互）。行数变化=表高变化，
 * 扩缩后随即重定尺。 */
static void mb_masterIrCountSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    mb_masterRegApplyCount(s_mb.irTable, s_mb.irCountSpin, &s_mb.irCount,
                           s_mb.irHex);
    mb_masterRewriteAddrCol(s_mb.irTable, s_mb.irAddr);
    mb_masterRegSyncViewport();
}

static void mb_masterHrCountSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    mb_masterRegApplyCount(s_mb.hrTable, s_mb.hrCountSpin, &s_mb.hrCount,
                           s_mb.hrHex);
    mb_masterRewriteAddrCol(s_mb.hrTable, s_mb.hrAddr);
    mb_masterRegSyncViewport();
}

/* 显示格式切换槽（activated；重排现表 + 轮询回填/编辑解析随新格式）。 */
static void mb_masterIrFmtSlot(XObject* sender, XVarList* args)
{
    int old = s_mb.irHex;
    (void)sender; (void)args;
    s_mb.irHex = !(s_mb.irFmtCombo &&
                   XComboBox_currentIndex(s_mb.irFmtCombo) == 1);
    mb_masterRegReformat(s_mb.irTable, old, s_mb.irHex);
}

static void mb_masterHrFmtSlot(XObject* sender, XVarList* args)
{
    int old = s_mb.hrHex;
    (void)sender; (void)args;
    s_mb.hrHex = !(s_mb.hrFmtCombo &&
                   XComboBox_currentIndex(s_mb.hrFmtCombo) == 1);
    mb_masterRegReformat(s_mb.hrTable, old, s_mb.hrHex);
}

/** @brief 地址列整列重写（起始地址变更/扩容补行后调用）：行 i 地址=
 *  起始+i，suppress 断环（防误改回写槽会再入）。 */
static void mb_masterRewriteAddrCol(XTableWidget* tbl, int start)
{
    int rows;
    int i;
    char txt[12];
    if (!tbl) return;
    rows = XTableWidget_rowCount(tbl);
    s_mb.regSuppress = true;
    for (i = 0; i < rows; ++i) {
        snprintf(txt, sizeof(txt), "0x%04X", (unsigned)(start + i));
        if (strcmp(xTwTextUtf8(tbl, i, 0), txt) != 0)
            xTwSetTextUtf8(tbl, i, 0, txt);
    }
    s_mb.regSuppress = false;
}

/* 起始地址变更槽：轮询单元/FC6 写/地址列全链=起始+行号，下一拍生效；
 * 表格地址列即时重写（值列不动，轮询自然刷新到新地址的值）。 */
static void mb_masterIrAddrSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    if (!s_mb.irAddrSpin) return;
    s_mb.irAddr = XSpinBox_value(s_mb.irAddrSpin);
    mb_masterRewriteAddrCol(s_mb.irTable, s_mb.irAddr);
}

static void mb_masterHrAddrSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    if (!s_mb.hrAddrSpin) return;
    s_mb.hrAddr = XSpinBox_value(s_mb.hrAddrSpin);
    mb_masterRewriteAddrCol(s_mb.hrTable, s_mb.hrAddr);
}

/* [10-19 框架编辑器迁移] 原手工挂框链（mb_masterRegEditBegin/RowSlot/
 * DblSlot，10-13/10-14 两轮根修的对象）整建制退役——编辑改由框架委托
 * 编辑器承担：双击（缺省 DoubleClicked 触发位）→edit()→内嵌行编辑器
 * （样式表 XItemLineEditor 规则着色），回车/失焦提交经基类
 * setItemText→模型 dataChanged 桥发 cellChanged 到
 * mb_masterRegCellChanged 落库。 */

/** @brief 寄存器值格/地址格提交核心（cellChanged 桥驱动，IR/HR 两表
 *  共用；表类型编译期由包装槽写死，行/列号取信号载荷）。
 *  - 值列（col==1）：16 进制解析→clamp→FC6 写模块（含单事务写让路，
 *    deferred 分支不回写文本=等回读 Fill 修正）→"0x%04X" 规范化差量
 *    回写（"abc"/越界提交后显示收敛）；
 *  - 地址列（col==0）：防误改回写（地址=行号 0 基，与从站表口径一致；
 *    挂载已设只读 flags，此处为双保险），已正确时早退。
 *  regSuppress（回填/扩容挂载/规范化回写）置位期间早退断环。
 *  [主站 IR 只读 2026-10-29] IR 表已关表级编辑门禁，用户侧进不了编辑，
 *  本核心的 IR 分支实际只剩地址列防误改与回填侧理论上可达（表级门禁
 *  + regSuppress 双保险）；协议层同样拒绝 IR 写（buildWriteRequest 只
 *  认 Coils/HoldingRegisters），故 IR 分支不会再发 FC6。 */
static void mb_masterRegCellChangedAt(XModbusRegisterType type, int row,
                                      int col)
{
    XTableWidget* tbl = (type == XModbusInputRegisters) ? s_mb.irTable
                                                        : s_mb.hrTable;
    int hex = (type == XModbusInputRegisters) ? s_mb.irHex : s_mb.hrHex;
    int base = (type == XModbusInputRegisters) ? s_mb.irAddr : s_mb.hrAddr;
    char txt[12];
    if (!tbl || row < 0 || row >= MB_SLAVE_REG_MAX_ROWS) return;
    if (s_mb.regSuppress) return;
    if (col == 0) {
        /* 地址=起始+行号（与轮询/写同源）。 */
        snprintf(txt, sizeof(txt), "0x%04X", (unsigned)(base + row));
        if (strcmp(xTwTextUtf8(tbl, row, 0), txt) != 0) {
            s_mb.regSuppress = true;
            xTwSetTextUtf8(tbl, row, 0, txt);
            s_mb.regSuppress = false;
        }
        return;
    }
    if (col != 1) return;
    {
        const char* text = xTwTextUtf8(tbl, row, 1);
        long val = mb_regParseText(text, hex);
        if (val < 0) val = 0;
        if (val > 0xFFFF) val = 0xFFFF;
        /* 写模块（回车=确认写；HR 可写，IR 写通常被模块拒——由应答
           体现）。基址+行号越出 65535 的行不写（地址空间外）。 */
        if (s_mb.device && base + row <= 65535) {
            XModbusDataUnit* unit;
            XModbusReply* reply;
            unit = XModbusDataUnit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                             type, (uint16_t)(base + row),
                                             1);
            if (unit) {
                XModbusDataUnit_setValue(unit, 0, (uint16_t)val);
                /* [写让路+单事务 2026-10-15] 同单点翻转：单事务模式下
                   在途读先让路暂存（后写胜出），回读完成空闲槽补发；
                   deferred 分支直接返回——文本保持用户原输入，等回读
                   Fill 修正。 */
                if (s_mb.singleTxMode && s_mb.pendingReply) {
                    if (s_mb.deferredWriteUnit)
                        XClassDelete(s_mb.deferredWriteUnit);
                    s_mb.deferredWriteUnit = unit;
                    return;
                }
                reply = XModbusClient_sendWriteRequest(
                    (XModbusClient*)s_mb.device, unit,
                    XSpinBox_value(s_mb.unitSpin), XModbusRequestPriority_Normal);
                XClassDelete(unit);
                if (reply) {
                    ++s_mb.reqCount;
                    /* [2026-12-01] 同步已收口的 reply 不能再挂槽/记在途。 */
                    if (!mb_masterReapEarlyFinished(reply)) {
                        s_mb.regPendingWriteReply = reply;
                        XObject_connect(
                            (XObject*)reply,
                            (size_t)XModbusReply_finished_signal(reply),
                            (XObject*)s_mb.root, mb_masterRegReplyDone,
                            XConnectionType_Direct);
                    }
                } else {
                    ++s_mb.errCount;
                }
            }
        }
        /* 规范化回写（差量）：编辑提交的原始文本收敛为当前格式口径。 */
        mb_regFormatText(txt, sizeof(txt), (uint16_t)val, hex);
        if (strcmp(xTwTextUtf8(tbl, row, 1), txt) != 0) {
            s_mb.regSuppress = true;
            xTwSetTextUtf8(tbl, row, 1, txt);
            s_mb.regSuppress = false;
        }
    }
}

static void mb_masterIrCellChanged(XObject* receiver, XVarList* args)
{
    int row = -1;
    int col = -1;
    (void)receiver;
    if (!args) return;
    {
        XVarList_args_2(args, int, vr, int, vc);
        row = vr;
        col = vc;
    }
    mb_masterRegCellChangedAt(XModbusInputRegisters, row, col);
}

static void mb_masterHrCellChanged(XObject* receiver, XVarList* args)
{
    int row = -1;
    int col = -1;
    (void)receiver;
    if (!args) return;
    {
        XVarList_args_2(args, int, vr, int, vc);
        row = vr;
        col = vc;
    }
    mb_masterRegCellChangedAt(XModbusHoldingRegisters, row, col);
}


/** @brief 寄存器回读回填 16 进制表（IR/HR 两表共用，行 i=地址 i）。
 *  regSuppress 包全程：setItem 经模型桥发 cellChanged，落库槽须早退
 *  （回读不是用户编辑）。框架编辑器开着时同 Qt 语义（数据变化不回写
 *  编辑器，提交以编辑器内容为准）。 */
static void mb_masterRegFillTable(XTableWidget* tbl,
                                  const XModbusDataUnit* result, int hex)
{
    int i;
    int rows;
    if (!result || !tbl) return;
    rows = XTableWidget_rowCount(tbl);
    s_mb.regSuppress = true;
    for (i = 0; i < (int)XModbusDataUnit_valueCount(result) && i < rows;
         ++i) {
        uint16_t v = XModbusDataUnit_value(result, (size_t)i);
        char text[12];
        mb_regFormatText(text, sizeof(text), v, hex);
        /* [脏区 2026-10-15] 同值跳过：setItem 已收窄为单格矩形失效，
           此处再免掉无变化写入——稳态轮询值不变时零像素失效，只有
           真变化的格子进脏区（Qt dataChanged 仅实际变更语义同）。 */
        if (strcmp(XTableWidgetItem_text_toUtf8(
                       XTableWidget_item(tbl, i, 1)), text) == 0)
            continue;  /* 值未变 ⇒ 不产生脏区。 */
        xTwSetTextUtf8(tbl, i, 1, text);
    }
    s_mb.regSuppress = false;
}

/** @brief 寄存器写应答回收（读应答走主轮询 pendingReply 机器——两表
 *  布局后无手动读；寄存器写只剩表格编辑 FC6 一条路）。
 *  [根修 2026-10-18 认领语义沿用] sender 不可信，按挂载槽位认领。 */
static void mb_masterRegReplyDone(XObject* sender, XVarList* args)
{
    XModbusReply* reply = NULL;
    (void)args;
    if (sender && sender == (XObject*)s_mb.regPendingWriteReply) {
        reply = s_mb.regPendingWriteReply;
    } else if (s_mb.regPendingWriteReply) {
        reply = s_mb.regPendingWriteReply;
    }
    if (!reply) return;
    s_mb.regPendingWriteReply = NULL;
    XObject_deleteLater((XObject*)reply);
}

static void mb_masterWriteCoil(int index, bool on);

static uint16_t s_mbDoWritten[4]; /* 已写线圈位图（64 点=4×16bit）。 */

/** @brief DO 勾选公共体：差量写——只把「勾选态≠已写态」的格写模块。
 *  [2026-10-13] 原全列 16 帧幂等写会触发模块写限流（错误 40 实证），
 *  且无差别重写放大流量；改为位图差量，单次点击=单帧。 */
static void mb_masterDoIdx(int idx, XVarList* args)
{
    int i;
    (void)idx; (void)args;
    if (s_mb.coilSyncBack) return; /* 状态回填不写模块。 */
    for (i = 0; i < s_mb.outCount && i < MB_SLAVE_MAX_POINTS; ++i) {
        bool on;
        uint16_t word, mask;
        if (!s_mb.outCells[i]) continue;
        on = XAbstractButton_isChecked((const XAbstractButton*)
                                           s_mb.outCells[i]);
        word = s_mbDoWritten[i >> 4];
        mask = (uint16_t)(1u << (i & 15));
        if (((word & mask) != 0) != on) {
            mb_masterWriteCoil(i, on);
            if (on) s_mbDoWritten[i >> 4] |= mask;
            else    s_mbDoWritten[i >> 4] &= (uint16_t)~mask;
        }
    }
}

static void mb_masterDoSlot0(XObject* sender, XVarList* args)
{
    mb_masterDoIdx(0, args);
}

static void mb_masterDoSlot1(XObject* sender, XVarList* args)
{
    (void)sender;
    mb_masterDoIdx(1, args);
}

static void mb_masterDoSlot2(XObject* sender, XVarList* args)
{
    (void)sender;
    mb_masterDoIdx(2, args);
}

static void mb_masterDoSlot3(XObject* sender, XVarList* args)
{
    (void)sender;
    mb_masterDoIdx(3, args);
}

static void mb_masterDoSlot4(XObject* sender, XVarList* args)
{
    (void)sender;
    mb_masterDoIdx(4, args);
}

static void mb_masterDoSlot5(XObject* sender, XVarList* args)
{
    (void)sender;
    mb_masterDoIdx(5, args);
}

static void mb_masterDoSlot6(XObject* sender, XVarList* args)
{
    (void)sender;
    mb_masterDoIdx(6, args);
}

static void mb_masterDoSlot7(XObject* sender, XVarList* args)
{
    (void)sender;
    mb_masterDoIdx(7, args);
}

static void mb_masterDoSlot8(XObject* sender, XVarList* args)
{
    (void)sender;
    mb_masterDoIdx(8, args);
}

static void mb_masterDoSlot9(XObject* sender, XVarList* args)
{
    (void)sender;
    mb_masterDoIdx(9, args);
}

static void mb_masterDoSlot10(XObject* sender, XVarList* args)
{
    (void)sender;
    mb_masterDoIdx(10, args);
}

static void mb_masterDoSlot11(XObject* sender, XVarList* args)
{
    (void)sender;
    mb_masterDoIdx(11, args);
}

static void mb_masterDoSlot12(XObject* sender, XVarList* args)
{
    (void)sender;
    mb_masterDoIdx(12, args);
}

static void mb_masterDoSlot13(XObject* sender, XVarList* args)
{
    (void)sender;
    mb_masterDoIdx(13, args);
}

static void mb_masterDoSlot14(XObject* sender, XVarList* args)
{
    (void)sender;
    mb_masterDoIdx(14, args);
}

static void mb_masterDoSlot15(XObject* sender, XVarList* args)
{
    (void)sender;
    mb_masterDoIdx(15, args);
}




/** @brief 重建输入/输出点网格（点数变更/重建连接时调用）。 */
static void mb_masterRepositionGrids(void); /* 灯格重摆 + 宿主高按行数落 */

static void mb_masterRebuildGrids(void)
{
    int i;
    /* [竖屏适配 2026-10-25] 纵距随档位：紧凑档 44（控件实高 40 达触控
     * 下限），宽档 22 维持桌面现状；横距与列数不随档（5 列×68=348 恒
     * 装得下 400 宽竖屏）。 */
    int pitch = mb_cellPitchH(s_mb.compact);
    if (!s_mb.inGridHost || !s_mb.outGridHost) return;
    for (i = 0; i < MB_SLAVE_MAX_POINTS; ++i) {
        if (s_mb.inCells[i]) {
            XClassDelete((XClass*)s_mb.inCells[i]);
            s_mb.inCells[i] = NULL;
        }
        if (s_mb.outCells[i]) {
            XClassDelete((XClass*)s_mb.outCells[i]);
            s_mb.outCells[i] = NULL;
        }
    }
    for (i = 0; i < s_mb.inCount; ++i) {
        MbDiLamp* cell = (MbDiLamp*)XMalloc_System(sizeof(MbDiLamp));
        if (!cell) break;
        MbDiLamp_init(cell, s_mb.inGridHost, i);
        XWidget_setGeometry((XWidget*)cell,
                            MB_GRID_X0 + (i % MB_GRID_COLS) * MB_CELL_W,
                            (i / MB_GRID_COLS) * pitch,
                            MB_CELL_W - 4, pitch - 4);
        s_mb.inCells[i] = cell;
    }
    for (i = 0; i < s_mb.outCount; ++i) {
        /* [2026-10-13 图形化] DO 单元=MbDoLamp 圆圈（绿=1 红=0 灰=未连接），
         * checkable 单击翻转→clicked→per-index 槽写线圈；未连接 setEnabled
         * false 禁点。 */
        MbDoLamp* cell = (MbDoLamp*)XMalloc_System(sizeof(MbDoLamp));
        if (!cell) break;
        MbDoLamp_init(cell, s_mb.outGridHost, i);
        XWidget_setGeometry((XWidget*)cell,
                            MB_GRID_X0 + (i % MB_GRID_COLS) * MB_CELL_W,
                            (i / MB_GRID_COLS) * pitch,
                            MB_CELL_W - 4, pitch - 4);
        {
            static void (*const kDoSlots[16])(XObject*, XVarList*) = {
                mb_masterDoSlot0, mb_masterDoSlot1, mb_masterDoSlot2,
                mb_masterDoSlot3, mb_masterDoSlot4, mb_masterDoSlot5,
                mb_masterDoSlot6, mb_masterDoSlot7, mb_masterDoSlot8,
                mb_masterDoSlot9, mb_masterDoSlot10, mb_masterDoSlot11,
                mb_masterDoSlot12, mb_masterDoSlot13, mb_masterDoSlot14,
                mb_masterDoSlot15
            };
            if (i < 16)
                XObject_connect((XObject*)cell,
                                  (size_t)XAbstractButton_clicked_signal(
                                      (XAbstractButton*)NULL, false),
                                  (XObject*)s_mb.outGridHost, kDoSlots[i],
                                  XConnectionType_Direct);
        }
        s_mb.outCells[i] = cell;
    }
    /* 宿主高度按重建后的实际行数重落（宽档旧口径写死 84 ⇒ >15 点裁切；
     * 点数变更/首次 build 两条路径都必须走这里，不能只依赖档位切换）。 */
    mb_masterRepositionGrids();
}

/** @brief 单事务模式多选框槽：记忆开关态（写路径按此态决定在途读
 *  未完成时让路暂存，还是沿用直发+超时重试级联的旧行为）。 */
static void mb_masterSingleTxSlot(XObject* sender, XVarList* args)
{
    (void)sender;
    if (args) {
        XVarList_args_1(args, bool, checked);
        s_mb.singleTxMode = checked;
    }
}

/** @brief 发送路径同步收口的 reply 必须直接回收，不能挂 finished 槽。
 *  [2026-12-01] 客户端在「未连接/定时器注册失败」分支会把 reply 以错误
 *  终态**同步**收口后再返回；finished 信号此刻早已发完，调用方随后
 *  connect 永远收不到回调 ⇒ pendingReply/regPendingWriteReply 永久悬挂
 *  ⇒ 界面从那一刻起不再轮询。这里统一：已 finished 的立即回收并计错。 */
static bool mb_masterReapEarlyFinished(XModbusReply* reply)
{
    if (!reply || !XModbusReply_isFinished(reply)) return false;
    if (XModbusReply_error(reply) != XModbusDevice_NoError) ++s_mb.errCount;
    XObject_deleteLater((XObject*)reply);
    mb_masterRefreshStats();
    return true;
}

/** @brief 输出全开/全关：逐格置勾选态并写模块。
 *  [根修 2026-10-18] 原实现 `sender == allOnBtn` 判向——同上，sender 非发射
 *  方，判向恒为假 ⇒ 全开被当成全关。拆成两个互不相似的槽，方向写死在
 *  编译期（与从站页 mb_slaveDoSetAll 同款）。 */
static void mb_masterDoSetAll(bool on)
{
    int i;
    if (!s_mb.device) return;
    s_mb.coilSyncBack = true; /* 批量置位不触发差量写。 */
    for (i = 0; i < s_mb.outCount && i < MB_SLAVE_MAX_POINTS; ++i) {
        if (s_mb.outCells[i]) {
            /* [冗余收口 2026-10-29] setChecked 框架已自刷
             * （XAbstractButton.c setChecked 末尾 XWidget_update），删手动补。 */
            XAbstractButton_setChecked((XAbstractButton*)s_mb.outCells[i], on);
        }
        if (on) s_mbDoWritten[i >> 4] |= (uint16_t)(1u << (i & 15));
        else    s_mbDoWritten[i >> 4] &= (uint16_t)~(1u << (i & 15));
    }
    s_mb.coilSyncBack = false;
    /* [2026-10-13] 模块对 FC5 连发只收末帧（实测 16 连发仅 DO15 生效）——
     * 全开/全关改单帧 FC15 写多线圈。 */
    {
        XModbusDataUnit* unit =
            XModbusDataUnit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                      XModbusCoils, 0,
                                      (size_t)s_mb.outCount);
        XModbusReply* reply;
        if (!unit) return;
        for (i = 0; i < s_mb.outCount; ++i)
            XModbusDataUnit_setValue(unit, (size_t)i, on ? 1u : 0u);
        /* [写让路+单事务 2026-10-15] 同单点翻转：单事务模式下在途读
           先让路暂存，回读完成空闲槽补发——远程 IO 单事务从机忙于
           应答轮询时会丢弃交叠写帧（全开掉全关直接根因）。 */
        if (s_mb.singleTxMode && s_mb.pendingReply) {
            if (s_mb.deferredWriteUnit)
                XClassDelete(s_mb.deferredWriteUnit);
            s_mb.deferredWriteUnit = unit;
            return;
        }
        reply = XModbusClient_sendWriteRequest((XModbusClient*)s_mb.device,
                                               unit,
                                               XSpinBox_value(s_mb.unitSpin), XModbusRequestPriority_Normal);
        XClassDelete(unit);
        if (reply) {
            ++s_mb.reqCount;
            /* [在途不回收 2026-10-28] 发送时 reply 仍由 client 持有，
             * 入回收槽会被 1s 回收拍删掉=野指针；改由 finished 槽入槽。
             * [2026-12-01] 同步已收口的 reply（未连接等）不能再挂槽。 */
            if (!mb_masterReapEarlyFinished(reply))
                XObject_connect((XObject*)reply,
                                  (size_t)XModbusReply_finished_signal(reply),
                                  (XObject*)s_mb.root, mb_masterWriteReplyDone,
                                  XConnectionType_Direct);
        } else {
            ++s_mb.errCount;
        }
    }
}

static void mb_masterAllOnSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    mb_masterDoSetAll(true);
}

static void mb_masterAllOffSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    mb_masterDoSetAll(false);
}

/** @brief 输出点翻转：写单线圈。 */
static void mb_masterWriteCoil(int index, bool on)
{
    fprintf(stderr, "[WC] idx=%d on=%d\n", index, (int)on);
    XModbusDataUnit* unit;
    XModbusReply* reply;
    if (!s_mb.device || index < 0 || index >= s_mb.outCount) return;
    unit = XModbusDataUnit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                     XModbusCoils, (uint16_t)index, 1);
    if (!unit) return;
    XModbusDataUnit_setValue(unit, 0, on ? 1u : 0u);
    /* [写让路+单事务 2026-10-15] 同全开/全关：单事务模式下在途读先
     * 让路暂存（后写胜出），回读完成空闲槽补发；关=沿用直发+1s 超时
     * ×重试级联的旧行为（简单从机丢交叠写帧时靠重试兜底）。 */
    if (s_mb.singleTxMode && s_mb.pendingReply) {
        if (s_mb.deferredWriteUnit)
            XClassDelete(s_mb.deferredWriteUnit);
        s_mb.deferredWriteUnit = unit;
        return;
    }
    reply = XModbusClient_sendWriteRequest((XModbusClient*)s_mb.device,
                                           unit, XSpinBox_value(s_mb.unitSpin), XModbusRequestPriority_Normal);
    fprintf(stderr, "[WC] send reply=%p\n", (void*)reply);
    XClassDelete(unit);
    if (reply) {
        ++s_mb.reqCount;
        /* [UAF 根修] 不可即刻 deleteLater：client 超时定时器仍持有该
         * Reply 引用，提前释放=定时器回调 UAF。挂 finished 自回收。
         * [2026-12-01] 同步已收口的 reply（未连接等）不能再挂槽。 */
        if (!mb_masterReapEarlyFinished(reply))
            XObject_connect((XObject*)reply,
                              (size_t)XModbusReply_finished_signal(reply),
                              (XObject*)s_mb.root, mb_masterWriteReplyDone,
                              XConnectionType_Direct);
    } else {
        ++s_mb.errCount;
    }
    /* 本地即时反馈（勾选态已由 toggled 置位；应答结果由统计行反映）。 */
}

/** @brief env XGUI_DEMO_MB_DO 程序化勾选槽：解析"0,3,7"式索引序列，
 *  逐个 XAbstractButton_click（等价用户点击；联调/回归用）。 */
static XTimer* s_mbDoAutoTimer = NULL;
static void mb_masterDoAutoSlot(void* userData, XTimerData* timer)
{
    const char* p;
    (void)userData; (void)timer;
    if (!s_mb.doAutoList) {
        if (s_mbDoAutoTimer) { XTimer_stop_base(s_mbDoAutoTimer); }
        return;
    }
    {
        const char* ap = XString_toUtf8(s_mb.doAutoList);
        if (ap && (strcmp(ap, "all") == 0 || strcmp(ap, "all-off") == 0)) {
            XObject* target = (strcmp(ap, "all") == 0)
                                  ? (XObject*)s_mb.allOnBtn
                                  : (XObject*)s_mb.allOffBtn;
            fprintf(stderr, "[AUTO-DO] %s click\n", ap);
            if (target)
                XAbstractButton_click((XAbstractButton*)target);
            if (s_mbDoAutoTimer) {
                XTimer_stop_base(s_mbDoAutoTimer);
                XObject_deleteLater((XObject*)s_mbDoAutoTimer);
                s_mbDoAutoTimer = NULL;
            }
            return;
        }
    }
    p = XString_toUtf8(s_mb.doAutoList);
    while (p && *p) {
        int idx = atoi(p);
        if (idx >= 0 && idx < s_mb.outCount && s_mb.outCells[idx]) {
                    XAbstractButton_click((XAbstractButton*)s_mb.outCells[idx]);
            XPrintf("XGuiWindowDemo: modbus autoDO %d clicked\n", idx);
        }
        p = strchr(p, ',');
        if (p) ++p;
    }
    /* 一次性序列：勾完即停定时器。回调栈内不可同步删自身
     * （XTimer_timeout_signal 返回后仍访问对象——ASan UAF 实证），
     * 交 deleteLater 异步回收（XObject 派生走异步释放约定）。 */
    if (s_mbDoAutoTimer) {
        XTimer_stop_base(s_mbDoAutoTimer);
        XObject_deleteLater((XObject*)s_mbDoAutoTimer);
        s_mbDoAutoTimer = NULL;
    }
}

/** @brief 发起一轮输入点（DiscreteInputs）/线圈（Coils）/寄存器两表轮询。
 *  [2026-10-24 寄存器区入轮询+两表布局] 原相位机只有 DI/DO 两相，寄存
 *  器表仅手动「读」刷新——联调时从站改寄存器值主站表不跟新（位区全同
 *  步、寄存器区恒旧值的反差即此缺口）。相位轮转扩为 **DI→DO→IR→HR 四
 *  相**：IR/HR 相各读对应表的 0..行数-1（地址=行号，与从站两表口径一致
 *  ），应答分别回填 IR/HR 表（同值跳过=稳态零像素失效）。四相共用
 *  pendingReply/写让路/回收机器：单事务门控与 deferred 写冲洗对新相自
 *  动生效，无新增并发面。 */
static void mb_masterPollOnce(void)
{
    XModbusReply* reply;
    int phase;
    if (!s_mb.device || s_mb.pendingReply) {
        /* [POLLTRACE] 在途门控跳过：RECV dt 大时这里的 SKIP 会连发。 */
        if (s_mb.pendingReply) mb_pollTrace("SKIP t=%.3f", mb_pollTraceNow());
        return;
    }
    /* 相位可用性轮转：DI 需输入点、DO 需输出点（[2026-10-13 DO 状态回读]
     * 模块勾选框回显），IR/HR 表行数>0 即参与。 */
    {
        int tries;
        for (tries = 0; tries < 4; ++tries) {
            if (s_mb.pollPhase == 0 && s_mb.inCount > 0) break;
            if (s_mb.pollPhase == 1 && s_mb.outCount > 0) break;
            if (s_mb.pollPhase == 2 && s_mb.irCount > 0) break;
            if (s_mb.pollPhase == 3 && s_mb.hrCount > 0) break;
            s_mb.pollPhase = (s_mb.pollPhase + 1) % 4;
        }
        if (tries >= 4) return; /* 四区皆不可用（防御，正常不可达）。 */
    }
    phase = s_mb.pollPhase;
    if (phase == 2 || phase == 3) {
        /* IR/HR 表：单元按 起始+行数 缓存复用，任一变更下一拍重建；
           越出 65535 地址空间的尾部行按协议上限钳掉（起始+数量-1
           >65535 时读不满，属正常协议行为，表格对应行保持旧文本）。 */
        XModbusDataUnit** unit = (phase == 2) ? &s_mb.irUnit : &s_mb.hrUnit;
        int isHr = (phase == 3);
        int base = isHr ? s_mb.hrAddr : s_mb.irAddr;
        int count = isHr ? s_mb.hrCount : s_mb.irCount;
        int cachedCount = isHr ? s_mb.hrUnitCountCache
                               : s_mb.irUnitCountCache;
        int cachedAddr = isHr ? s_mb.hrUnitAddrCache : s_mb.irUnitAddrCache;
        if (base < 0) base = 0;
        if (base > 65535) base = 65535;
        if (base + count > 65536) count = 65536 - base;
        if (count <= 0) {
            s_mb.pollPhase = (s_mb.pollPhase + 1) % 4;
            return;
        }
        if (!*unit || cachedCount != count || cachedAddr != base) {
            if (*unit) XClassDelete(*unit);
            *unit = XModbusDataUnit_create_ex(
                XCLASS_DEFAULT_MEMORY_TYPE,
                isHr ? XModbusHoldingRegisters : XModbusInputRegisters,
                (uint16_t)base, (size_t)count);
            if (!*unit) return;
            if (isHr) {
                s_mb.hrUnitCountCache = count;
                s_mb.hrUnitAddrCache = base;
            } else {
                s_mb.irUnitCountCache = count;
                s_mb.irUnitAddrCache = base;
            }
        }
        reply = XModbusClient_sendReadRequest((XModbusClient*)s_mb.device,
                                              *unit,
                                              XSpinBox_value(s_mb.unitSpin), XModbusRequestPriority_Normal);
    } else if (phase == 1) {
        /* [整字节读 2026-11-25] 位区读请求至少取满一字节(8 点)：
         * 部分继电器板(实测 2 路模块, 站号 10 / 9600)在 qty<8 时回非标
         * 5 字节帧——数据位缺失, 末两字节其实是"仅头 3 字节"的 CRC,
         * 且字节数位被 CRC 低位占用(0x91=145) ⇒ 框架算出期望帧长 150,
         * 拒收后干等 1000ms 请求超时 ×3 重试 ⇒ 100ms 轮询看起来每帧 1s。
         * qty=8 回标准 6 字节帧(0A 01 01 00 53 AC)即正常收口。
         * 回显仍在应答槽 clamp 到 outCount, 不会多显示。 */
        int readQty = s_mb.outCount < 8 ? 8 : s_mb.outCount;
        if (!s_mb.coilUnit) {
            s_mb.coilUnit = XModbusDataUnit_create_ex(
                XCLASS_DEFAULT_MEMORY_TYPE, XModbusCoils, 0,
                (size_t)readQty);
            if (!s_mb.coilUnit) return;
        }
        reply = XModbusClient_sendReadRequest((XModbusClient*)s_mb.device,
                                              s_mb.coilUnit,
                                              XSpinBox_value(s_mb.unitSpin), XModbusRequestPriority_Normal);
    } else {
        /* [整字节读 2026-11-25] 同上：离散输入也按 >=8 点读, 避免
         * qty<8 时该板子回非标短帧触发 1s 超时级联。DI 本来多为 8。 */
        int readQty = s_mb.inCount < 8 ? 8 : s_mb.inCount;
        if (!s_mb.pollUnit) {
            s_mb.pollUnit = XModbusDataUnit_create_ex(
                XCLASS_DEFAULT_MEMORY_TYPE, XModbusDiscreteInputs, 0,
                (size_t)readQty);
            if (!s_mb.pollUnit) return;
        }
        reply = XModbusClient_sendReadRequest((XModbusClient*)s_mb.device,
                                              s_mb.pollUnit,
                                              XSpinBox_value(s_mb.unitSpin), XModbusRequestPriority_Normal);
    }
    if (reply) {
        ++s_mb.reqCount;
        /* [2026-12-01] 同步已收口（未连接/定时器资源耗尽）⇒ 不挂 pending：
         * finished 已发完，再 connect 永远收不到回调，轮询会永久停摆。 */
        if (mb_masterReapEarlyFinished(reply)) {
            /* 同步失败：本拍无在途，下一拍继续（不挂 pending） */
        } else {
            s_mb.pollPhaseSent = phase;
            s_mb.pendingReply = reply;
            /* [POLLTRACE] 记录发送时刻，RECV 端算在途时长。 */
            mb_traceLastSendT = mb_pollTraceNow();
            mb_pollTrace("SEND phase=%d", phase);
            XObject_connect((XObject*)reply,
                              (size_t)XModbusReply_finished_signal(reply),
                              (XObject*)s_mb.root, mb_masterOnReply,
                              XConnectionType_Direct);
        }
    } else {
        /* [连接反馈 2026-10-27] 发送失败（未连接/连接中）也刷统计：
           断链期「错误」上涨是用户可见的活性信号（此前只记账不上屏）。 */
        ++s_mb.errCount;
        mb_masterRefreshStats();
    }
    s_mb.pollPhase = (s_mb.pollPhase + 1) % 4; /* 下一拍换相。 */
}

/** @brief 轮询定时器回调（XTimer 显式对象）。 */
static void mb_masterPollTimerCb(void* userData, XTimerData* timer)
{
    double now;
    double expectMs;
    (void)userData; (void)timer;
    ++s_mb.timerTick;
    /* [POLLTRACE] tick 间隔缺口检测（主循环冻结/时间轮失速探针）。 */
    now = mb_pollTraceNow();
    expectMs = s_mb.pollSpin ? (double)XSpinBox_value(s_mb.pollSpin) : 200.0;
    if (mb_traceLastTickT > 0.0 &&
        (now - mb_traceLastTickT) * 1000.0 > expectMs + 200.0)
        mb_pollTrace("TICKGAP gap=%.3f expect=%.0fms pending=%d",
                     now - mb_traceLastTickT, expectMs,
                     s_mb.pendingReply ? 1 : 0);
    mb_traceLastTickT = now;
    /* [485 长稳诊断 2026-12-01] POLLTRACE 下周期性打 fd 表占用与两枚定时器
     * id：用来区分「定时器 fd 没归还（fd 表逐步占满）」与「在途请求没等到
     * 超时（m_currentReply 悬挂）」。两者现象都是请求数停死、错误数不涨。 */
    if (mb_pollTraceOn && s_mb.device && s_mb.timerTick % 250 == 0 &&
        s_mb.channelCombo &&
        XComboBox_currentIndex(s_mb.channelCombo) == MB_MASTER_RTU) {
        int i;
        int used = 0, timers = 0, nClient = 0, nPort = 0, nOther = 0;
        XMemoryStatistics ms = XMemory_statistics_2(XMEMORY_TYPE_MULTIPOOL);
        XSerialPort* sports = XModbusRtuSerialClient_serialPort(
            (XModbusRtuSerialClient*)s_mb.device);
        for (i = 0; i < XFD_TABLE_SIZE; ++i) {
            XFileDescriptor* d = XFd_get((XFd)i);
            if (!d) continue;
            ++used;
            if (XFd_type((XFd)i) != XFD_TYPE_TIMER) continue;
            ++timers;
            if (d->object == (void*)s_mb.device) ++nClient;
            else if (d->object == (void*)sports) ++nPort;
            else ++nOther;
        }
        mb_pollTrace("FD used=%d/%d timers=%d client=%d port=%d other=%d "
                     "pool=%zu/%zu itf=%d to=%d pending=%d req=%u err=%u",
                     used, (int)XFD_TABLE_SIZE, timers, nClient, nPort, nOther,
                     ms.poolUsedBytes, ms.poolTotalBytes,
                     (int)((XModbusRtuSerialClient*)s_mb.device)->m_interFrameTimer,
                     (int)((XModbusClient*)s_mb.device)->m_timeoutTimer,
                     s_mb.pendingReply ? 1 : 0, s_mb.reqCount, s_mb.errCount);
    }
    mb_masterPollOnce();
}

/** @brief 轮询周期输入变化：即时改写运行中定时器周期（XTimer 周期
 *  触发重装订时读当前 interval，下一拍即生效，无需重启）。 */
static void mb_masterPollPeriodSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    if (s_mb.pollTimer && s_mb.pollSpin)
        XTimer_setInterval(s_mb.pollTimer,
                           (size_t)XSpinBox_value(s_mb.pollSpin));
}

/** @brief 写应答完成：回收一次性 Reply。 */
static void mb_masterWriteReplyDone(XObject* sender, XVarList* args)
{
    (void)args;
    (void)sender;
    /* [回收机制退役 2026-10-29] 原「finished 后入回收槽、1s 独立拍删」
     * 退役，改 finished 槽内直接 deleteLater。安全性依据见 s_mb 结构体
     * 回收机制退役注（环深门控拦截嵌套泵内兑现 + client A4 不变式）。
     * 槽首参是接收者，真正的发出者用 XObject_sender 取（框架 directEmit
     * 传 receiver，见 XSignalSlot.c:290）。 */
    XObject* sigSender = XObject_sender((XObject*)s_mb.root);
    if (!sigSender) return;
    XObject_deleteLater(sigSender);
}

/** @brief 收读应答：刷新输入点网格 + 回收 Reply。 */
static void mb_masterOnReply(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    /* [POLLTRACE] 在途时长：dt≈1.0s 量级=「1s 超时+重试」路径
     * （正常 LAN 应答 <50ms）；配合 SKIP 连发与 TICKGAP 缺失即可分辨
     * 「Modbus 在途挂起」与「主循环冻结」。 */
    mb_pollTrace("RECV dt=%.3f", mb_pollTraceNow() - mb_traceLastSendT);
    {
        /* [reply 归属修复 2026-10-28] 本槽挂在**每个**读应答的 finished
         * 信号上，槽首参是接收者（框架 directEmit 传 receiver，见
         * XSignalSlot.c:290）⇒ 真正的发出者要用 XObject_sender 取。
         * 原实现恒取 s_mb.pendingReply（最新那条），在「写让路」与轮询
         * 读两个在途并存时会**回收错对象**——把仍在 client 队列/在途的
         * reply 提前删掉，client 随后用它应答即野指针崩溃（RTU 主站
         * 收到第一帧应答即崩，栈见 XModbusPdu_setFunctionCode）。 */
        XObject* sigSender = XObject_sender((XObject*)s_mb.root);
        XModbusReply* reply = (XModbusReply*)sigSender;
        if (!reply) reply = s_mb.pendingReply; /* 兜底：无发送者上下文。 */
        if (!reply) {
            /* 无可回收对象：仍要走下面的「写让路」补发逻辑，故不早退。 */
        } else {
        if (reply == s_mb.pendingReply) s_mb.pendingReply = NULL;
        if (XModbusReply_error(reply) == XModbusDevice_NoError) {
            const XModbusDataUnit* result = XModbusReply_result_const(reply);
            if (result && s_mb.pollPhaseSent == 2) {
                /* IR 表回读回填（从站改值主站表跟新；同值跳过=稳态零
                   像素失效，见 mb_masterRegFillTable）。 */
                mb_masterRegFillTable(s_mb.irTable, result, s_mb.irHex);
            } else if (result && s_mb.pollPhaseSent == 3) {
                /* HR 表回读回填（同上）。 */
                mb_masterRegFillTable(s_mb.hrTable, result, s_mb.hrHex);
            } else if (result && s_mb.pollPhaseSent == 1) {
                /* DO 线圈回读：回填勾选框（勾选态=模块真实线圈位）。 */
                int i;
                size_t n = XModbusDataUnit_valueCount(result);
                if (n > (size_t)s_mb.outCount) n = (size_t)s_mb.outCount;
                s_mb.coilSyncBack = true; /* 抑制差量写回环。 */
                for (i = 0; i < (int)n; ++i) {
                    uint16_t v = XModbusDataUnit_value(result, (size_t)i);
                    if (s_mb.outCells[i]) {
                        XAbstractButton_setChecked(
                            (XAbstractButton*)s_mb.outCells[i], v != 0);
                        /* 位图同步：模块态即已写态。setChecked 框架
                         * 已自刷（XAbstractButton.c setChecked 末尾
                         * XWidget_update），手动 update 已删。 */
                        if (v) s_mbDoWritten[i >> 4] |= (uint16_t)(1u << (i & 15));
                        else    s_mbDoWritten[i >> 4] &= (uint16_t)~(1u << (i & 15));
                    }
                }
                s_mb.coilSyncBack = false;
            } else if (result) {
                int i;
                size_t n = XModbusDataUnit_valueCount(result);
                if (n > (size_t)s_mb.inCount) n = (size_t)s_mb.inCount;
                for (i = 0; i < (int)n; ++i) {
                    uint16_t v = XModbusDataUnit_value(result, (size_t)i);
                    if (s_mb.inCells[i])
                        MbDiLamp_setOn(s_mb.inCells[i], v != 0);
                }
            }
        } else {
            ++s_mb.errCount;
        }
        /* [回收机制退役 2026-10-29] 原 retiredReply 1s 独立拍删退役，改
         * finished 槽内直接 deleteLater（与写应答槽同口径，亦消除两机制
         * 并存的二次释放风险）。安全性依据见 s_mb 结构体回收机制退役注：
         * 环深门控保证 DeferredDelete 不在嵌套泵内 posting 链存续期兑现
         * （实证探针 2026-10-29：泵内帧持指针安全），client A4 不变式
         * 保证 finished 返回后 client 零引用。 */
        XObject_deleteLater((XObject*)reply);
        }
    }
    /* [写让路 2026-10-15] 读应答完成=空闲槽：补发暂存的写请求（全开/
       全关/单点翻转在轮询在途时到达的写，此前被暂存让路）。空闲槽发出
       保证单事务从机只见串行请求，写不丢不卡。 */
    if (s_mb.deferredWriteUnit && !s_mb.pendingReply) {
        XModbusReply* wreply = XModbusClient_sendWriteRequest(
            (XModbusClient*)s_mb.device, s_mb.deferredWriteUnit,
            XSpinBox_value(s_mb.unitSpin), XModbusRequestPriority_Normal);
        if (wreply) {
            ++s_mb.reqCount;
            /* [在途不回收 2026-10-28] 同上：finished 时再入回收槽。
             * [2026-12-01] 同步已收口的 reply 不能再挂槽。 */
            if (!mb_masterReapEarlyFinished(wreply))
                XObject_connect((XObject*)wreply,
                                  (size_t)XModbusReply_finished_signal(wreply),
                                  (XObject*)s_mb.root, mb_masterWriteReplyDone,
                                  XConnectionType_Direct);
        } else {
            ++s_mb.errCount;
        }
        XClassDelete(s_mb.deferredWriteUnit);
        s_mb.deferredWriteUnit = NULL;
    }
    /* [应答驱动续拍 2026-10-29] 上一拍已耗时≥设定周期时立即续拍，不再
     * 干等定时器下一个边界。原实现是纯「定时器拍 + 在途门控」：若应答在
     * 拍边界之后才回来（例如 50ms 周期、应答 60ms 到），本拍只能整拍空
     * 转，下一拍要再等满 50ms ⇒ 实际周期退化成 2×设定值，链路上凭空多
     * 出一整拍空闲。真机实测（桌面主站 ↔ RK3568 从站）请求间隔分布
     * 47/94/110ms 三簇并存，正是「撞上边界」与「错过边界等整拍」的混
     * 合。改为：应答收口后若已过设定周期即直接续拍（相位由应答对齐），
     * 未到周期则仍由定时器在边界兑现（不打破限速语义）。
     * 安全前提：本槽处于 reply finished 同步链内，client 的收口路径在
     * `if (!client->m_currentReply) startNewRequest()` 之后才返回，此处
     * 提交新请求会被 sendRawRequest 的内层泵立即发出并由 m_currentReply
     * 占位，不会与「外层再泵」抢同一条队列（同 deferredWrite 写让路的
     * 既有安全论证）。仅在无在途、无暂存写时续拍。 */
    if (!s_mb.pendingReply && !s_mb.deferredWriteUnit && s_mb.device) {
        double expectMs = s_mb.pollSpin
                              ? (double)XSpinBox_value(s_mb.pollSpin) : 200.0;
        if (mb_traceLastSendT > 0.0 &&
            (mb_pollTraceNow() - mb_traceLastSendT) * 1000.0 >= expectMs)
            mb_masterPollOnce();
    }
    /* 刷新统计行。 */
    mb_masterRefreshStats();
}

/** @brief 统计行刷新（应答回收与轮询发送失败两路共用）。[连接反馈
 *  2026-10-27] 此前只在应答槽刷——连接不通时每拍发送失败只递增
 *  errCount 无上屏，统计两数冻结成「假死」观感；发送失败路也刷后，
 *  断链期「错误」持续上涨本身即活性提示。 */
static void mb_masterRefreshStats(void)
{
    if (s_mb.statLabel) {
        char buf[96];
        snprintf(buf, sizeof(buf),
                 "\xE8\xAF\xB7\xE6\xB1\x82: %u  \xE9\x94\x99\xE8\xAF\xAF: %u",
                 s_mb.reqCount, s_mb.errCount); /* 请求: n 错误: n */
        XLabel_setText_2(s_mb.statLabel, buf);
    }
}

/** @brief 页内状态行更新（主显示面，随状态/重试自由刷新）。 */
static void mb_masterStateText(const char* text)
{
    if (s_mb.stateLabel)
        XLabel_setText_2(s_mb.stateLabel, text);
}

/** @brief 主窗底部状态栏推送（episode 级提醒）：同文去重+failHinted
 *  闸由调用侧把关——自动重连 2s 一轮让 Connecting/Unconnected 反复
 *  翻转，无闸状态栏会被同组文本循环刷屏。 */
static void mb_masterPushHint(const char* text)
{
    if (!s_mb.statusFn) return;
    if (strncmp(text, s_mb.lastHint, sizeof(s_mb.lastHint)) == 0) return;
    s_mb.statusFn(s_mb.statusUser, text);
    snprintf(s_mb.lastHint, sizeof(s_mb.lastHint), "%s", text);
}

static void mb_masterStopEngine(void)
{
    if (s_mb.pollTimer) {
        XTimer_stop_base(s_mb.pollTimer);
        XClassDelete((XClass*)s_mb.pollTimer);
        s_mb.pollTimer = NULL;
    }
    s_mb.failHinted = false;
    s_mb.everConnected = false;
    s_mb.lastErr[0] = '\0';
    s_mb.lastHint[0] = '\0';
    /* [2026-10-13 断开 UAF 根修二] Reply 一律不在此 deleteLater：
     * 在途 pendingReply 断开时会经 client clearAllPendingRequests 走
     * setError→finished→我们的 retire 槽（回收定时器随后删）；已 retire
     * 的可能已被回收定时器 deleteLater 过——同指针二次 deleteLater=
     * DeferredDelete 双排=处理已 free 对象（ASan 崩点实证）。 */
    s_mb.pendingReply = NULL;
    if (s_mb.deferredWriteUnit) {
        XClassDelete(s_mb.deferredWriteUnit);
        s_mb.deferredWriteUnit = NULL;
    }
    if (s_mb.pollUnit) {
        XClassDelete(s_mb.pollUnit);
        s_mb.pollUnit = NULL;
    }
    if (s_mb.coilUnit) {
        XClassDelete(s_mb.coilUnit);
        s_mb.coilUnit = NULL;
    }
    if (s_mb.irUnit) {
        XClassDelete(s_mb.irUnit);
        s_mb.irUnit = NULL;
    }
    if (s_mb.hrUnit) {
        XClassDelete(s_mb.hrUnit);
        s_mb.hrUnit = NULL;
    }
    s_mb.pollPhase = 0;
    s_mb.pollPhaseSent = 0;
    if (s_mb.device) {
        /* [2026-10-13 断开 UAF 根修] 先关自动重连再断：主动断开也会走
         * socket disconnected 回调，autoReconnect 开着时库内会挂 2s
         * 重连定时器——重连触发时 device 已被本函数 deleteLater=UAF
         * （用户点断开秒崩实证）。 */
        XModbusDevice* dev = s_mb.device;
        /* [连接反馈 2026-10-27] 先摘引用再断：close() 同步发
         * stateChanged(Unconnected)，引用还在时状态槽会把用户主动断开
         * 误报成「断线重连中」（主动断开≠断线）。 */
        s_mb.device = NULL;
        XModbusClient_setAutoReconnect((XModbusClient*)dev, false);
        XModbusDevice_disconnectDevice(dev);
        XObject_deleteLater(dev);
    }
    /* [连接门控] 断开后 DO 圆圈禁点（灰圈）。 */
    {
        int di;
        for (di = 0; di < MB_SLAVE_MAX_POINTS; ++di)
            if (s_mb.outCells[di])
                XWidget_setEnabled((XWidget*)s_mb.outCells[di], false);
    }
    /* [配置门控 2026-10-24] 断开解锁配置控件。 */
    mb_masterSetRegCfgEnabled(true);
    if (s_mb.stateLabel)
        XLabel_setText_2(s_mb.stateLabel,
                         "\xE6\x9C\xAA\xE8\xBF\x9E\xE6\x8E\xA5"); /* 未连接 */
}

/** @brief 按当前面板配置建引擎并连接（TCP/串口分支）。 */
static void mb_masterStartEngine(void)
{
    int channel = s_mb.channelCombo
                      ? XComboBox_currentIndex(s_mb.channelCombo) : 0;
    XModbusDevice* dev = NULL;
    XVariant* var;

    mb_masterStopEngine();

#if XMODBUS_TCP_ON
    if (channel == MB_MASTER_TCP) {
        XModbusTcpClient* cli = XModbusTcpClient_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE);
        if (!cli) return;
        dev = (XModbusDevice*)cli;
        {
            const char* addr = s_mb.tcpAddrEdit
                ? XLineEdit_text(s_mb.tcpAddrEdit) : "127.0.0.1";
            int port = s_mb.tcpPortEdit ? atoi(XLineEdit_text(s_mb.tcpPortEdit))
                                        : 15020;
            if (port <= 0 || port > 65535) port = 15020;
            var = XString_toVariant(XString_create_utf8(addr));
            if (var) {
                XModbusDevice_setConnectionParameter_move(dev,
                    XModbusDevice_NetworkAddressParameter, var);
                var = NULL;
            }
            var = XVariant_create_int(port);
            if (var) {
                XModbusDevice_setConnectionParameter_move(dev,
                    XModbusDevice_NetworkPortParameter, var);
                var = NULL;
            }
        }
    }
#endif
#if XMODBUS_RTU_ON
    if (channel == MB_MASTER_RTU) {
        XModbusRtuSerialClient* cli = XModbusRtuSerialClient_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE);
        if (!cli) return;
        dev = (XModbusDevice*)cli;
        {
            const char* name = s_mb.serialNameCombo
                ? XComboBox_currentText_2(s_mb.serialNameCombo) : "";
            int baud = 9600;
            if (!name || !name[0]) name = MB_DEFAULT_SERIAL_NAME;
            baud = mb_parseBaudCombo(s_mb.serialBaudCombo);
            if (baud <= 0) baud = 9600;
            var = XString_toVariant(XString_create_utf8(name));
            if (var) {
                XModbusDevice_setConnectionParameter_move(dev,
                    XModbusDevice_SerialPortNameParameter, var);
                var = NULL;
            }
            var = XVariant_create_int(baud);
            if (var) {
                XModbusDevice_setConnectionParameter_move(dev,
                    XModbusDevice_SerialBaudRateParameter, var);
                var = NULL;
            }
            var = XVariant_create_int(XSerialPort_Data8);
            if (var) {
                XModbusDevice_setConnectionParameter_move(dev,
                    XModbusDevice_SerialDataBitsParameter, var);
                var = NULL;
            }
            var = XVariant_create_int(XSerialPort_NoParity);
            if (var) {
                XModbusDevice_setConnectionParameter_move(dev,
                    XModbusDevice_SerialParityParameter, var);
                var = NULL;
            }
            var = XVariant_create_int(XSerialPort_OneStop);
            if (var) {
                XModbusDevice_setConnectionParameter_move(dev,
                    XModbusDevice_SerialStopBitsParameter, var);
                var = NULL;
            }
        }
    }
#endif
    if (!dev) return;

    /* 真机 IO 模块多带单连接/请求限额保护，周期断连由库内自动重连承接。 */
    XModbusClient_setAutoReconnect((XModbusClient*)dev, true);
    XModbusClient_setReconnectInterval((XModbusClient*)dev, 2000);
    /* [信号先挂后连 2026-10-28] stateChanged/errorOccurred 必须**先挂**再
     * connectDevice：串口 RTU 的 open() 成功即同步置 Connected 并发信号，
     * 信号晚挂会漏掉这一拍 ⇒ 状态行永远停在「连接中...」（用户实证）。
     * 同时先把 s_mb.device 挂上——状态槽首行判 s_mb.device 为空即返回。 */
    s_mb.device = dev;
    XObject_connect((XObject*)dev,
                      (size_t)XModbusDevice_stateChanged_signal(dev,
                          XModbusDevice_UnconnectedState),
                      (XObject*)s_mb.root, mb_masterStateSlot,
                      XConnectionType_Direct);
    /* [连接反馈 2026-10-27] 错误信号挂接：连接失败/通信错误的
     * 具体原因走此路（此前设备 errorOccurred 无页面监听）。 */
    XObject_connect((XObject*)dev,
                      (size_t)XModbusDevice_errorOccurred_signal(dev,
                          XModbusDevice_ConnectionError),
                      (XObject*)s_mb.root, mb_masterErrorSlot,
                      XConnectionType_Direct);
    if (XModbusDevice_connectDevice(dev)) {
        s_mb.pollTimer = XTimer_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        if (s_mb.pollTimer) {
            XTimer_setInterval(s_mb.pollTimer,
                (size_t)(s_mb.pollSpin ? XSpinBox_value(s_mb.pollSpin)
                                       : 1000));
            XTimer_setTimerCallback(s_mb.pollTimer, mb_masterPollTimerCb);
            XTimer_setUserData(s_mb.pollTimer, NULL);
            XTimer_start_base(s_mb.pollTimer);
        }
        /* [连接反馈 2026-10-27] TCP 连接是异步的：connectDevice 返回
         * true 只代表「连接尝试已发起」。此前此处乐观写「已连接(轮询
         * 中)」——对方 IP 不通时该文案一直停到内核超时，轮询拍拍失败
         * 却无任何提示。现写「连接中」，真正建立由 stateChanged
         * (ConnectedState) 翻牌（状态槽接管）。 */
        s_mb.failHinted = false;
        s_mb.everConnected = false;
        s_mb.lastErr[0] = '\0';
        s_mb.lastHint[0] = '\0'; /* 新 episode：状态栏去重表清零。 */
        /* [已连接别被覆盖 2026-10-28] 串口 RTU 的 open() 成功即同步置
         * Connected——信号先挂后连（见上），状态槽此刻已把状态行刷成
         * 「已连接(轮询中)」；此处再无条件写「连接中...」会把它盖回去
         * （用户实证：一直显示连接中）。故按当前态择文案。 */
        if (XModbusDevice_state(dev) != XModbusDevice_ConnectedState) {
            mb_masterStateText(
                "\xE8\xBF\x9E\xE6\x8E\xA5\xE4\xB8\xAD..."); /* 连接中... */
            mb_masterPushHint(
                "Modbus\xE4\xB8\xBB\xE7\xAB\x99: "
                "\xE8\xBF\x9E\xE6\x8E\xA5\xE4\xB8\xAD..."); /* Modbus主站: 连接中... */
        }
        XMemset(s_mbDoWritten, 0, sizeof(s_mbDoWritten)); /* 重连后模块线圈态=初始 0。 */
        /* [连接门控] 连接成功 DO 圆圈可点。 */
        {
            int di;
            for (di = 0; di < s_mb.outCount && di < MB_SLAVE_MAX_POINTS; ++di)
                if (s_mb.outCells[di])
                    XWidget_setEnabled((XWidget*)s_mb.outCells[di], true);
        }
        /* [配置门控 2026-10-24] 会话中途禁改 起始/数量/重建/IO 点数。 */
        mb_masterSetRegCfgEnabled(false);
        XPushButton_setText_2(s_mb.connectBtn,
                              "\xE6\x96\xAD\xE5\xBC\x80"); /* 断开 */
    } else {
        /* 连接失败：摘引用（状态槽/错误槽以 s_mb.device 为准）再销毁。 */
        s_mb.device = NULL;
        XObject_deleteLater(dev);
        if (s_mb.stateLabel)
            XLabel_setText_2(s_mb.stateLabel,
                             "\xE8\xBF\x9E\xE6\x8E\xA5\xE5\xA4\xB1\xE8\xB4\xA5");
                             /* 连接失败 */
        mb_masterPushHint(
            "Modbus\xE4\xB8\xBB\xE7\xAB\x99: "
            "\xE8\xBF\x9E\xE6\x8E\xA5\xE5\xA4\xB1\xE8\xB4\xA5"); /* Modbus主站: 连接失败 */
    }
}

/** @brief 断开回归联调槽：5 秒后程序化点断开。 */
static void mb_masterDisconnectAutoSlot(void* userData, XTimerData* timer)
{
    (void)userData; (void)timer;
    if (s_mb.connectBtn)
        XAbstractButton_click((XAbstractButton*)s_mb.connectBtn);
}

/** @brief 设备错误槽（[连接反馈 2026-10-27]）：留取最近错误文本供状态
 *  行拼接；「连接中」态的首错推一次状态栏（episode 闸）。NoError 直
 *  接忽略——open()/onConnected 用 setError(NoError) 做「清错误」动作，
 *  误留痕会让状态行拼出「断线重连中: No error」、且在慢失败（IP 不
 *  通）场景于连接真正失败前误推「连接失败」。Unconnected 态的
 *  errorOccurred 是断线后轮询空转的 "Not connected"（每拍一发）
 *  ——原因已在状态行覆盖，不提示防刷屏。 */
static void mb_masterErrorSlot(XObject* sender, XVarList* args)
{
    XModbusDevice* dev = s_mb.device;
    XString* es;
    (void)sender; (void)args;
    if (!dev) return;
    if (XModbusDevice_error(dev) == XModbusDevice_NoError) return;
    /* [POLLTRACE] 设备错误事件（含通信错误/超时上抛）。 */
    mb_pollTrace("ERR code=%d", (int)XModbusDevice_error(dev));
    es = XModbusDevice_errorString(dev); /* 副本，调用者释放。 */
    if (es) {
        const char* utf8 = XString_toUtf8(es);
        if (utf8 && utf8[0])
            snprintf(s_mb.lastErr, sizeof(s_mb.lastErr), "%s", utf8);
        XClassDelete(es);
    }
    if (XModbusDevice_state(dev) != XModbusDevice_ConnectingState)
        return; /* 断线空转噪声：状态行已覆盖。 */
    if (!s_mb.failHinted) {
        mb_masterPushHint(
            "Modbus\xE4\xB8\xBB\xE7\xAB\x99: "
            "\xE8\xBF\x9E\xE6\x8E\xA5\xE5\xA4\xB1\xE8\xB4\xA5,"
            "\xE8\x87\xAA\xE5\x8A\xA8\xE9\x87\x8D\xE8\xBF\x9E\xE4\xB8\xAD"
            "(\xE6\xA3\x80\xE6\x9F\xA5\xE6\x9C\x8D\xE5\x8A\xA1\xE5\x99\xA8"
            "IP/\xE7\xAB\xAF\xE5\x8F\xA3)");
            /* Modbus主站: 连接失败,自动重连中(检查服务器IP/端口) */
        s_mb.failHinted = true;
    }
}

/** @brief 设备状态槽：[连接反馈 2026-10-27] 三态接管。此前只在
 *  Unconnected 写「断线重连中」，且 startEngine 发起后乐观写「已连接」
 *  ——TCP 异步连接下对方 IP 不通时页面会误导性停在该文案直到内核
 *  超时。现：Connecting=连接中(重试第N次)；Connected=已连接(轮询中)
 *  （同时清故障闸）；Unconnected=断线重连中:最近错误，episode 首次
 *  推状态栏。自动重连由 XModbusClient 内置定时器承担。 */
static void mb_masterStateSlot(XObject* sender, XVarList* args)
{
    (void)sender;
    if (!s_mb.device) return; /* 用户主动断开（引用已摘）：不进提示链。 */
    /* [POLLTRACE] 状态事件：0=Unconnected 1=Connecting 2=Connected。 */
    mb_pollTrace("STATE st=%d", (int)XModbusDevice_state(s_mb.device));
    if (args) {
        XVarList_args_1(args, int, state);
        (void)state;
    }
    switch (XModbusDevice_state(s_mb.device)) {
    case XModbusDevice_ConnectedState:
        s_mb.everConnected = true;
        s_mb.failHinted = false;
        s_mb.lastErr[0] = '\0';
        mb_masterStateText(
            "\xE5\xB7\xB2\xE8\xBF\x9E\xE6\x8E\xA5"
            "(\xE8\xBD\xAE\xE8\xAF\xA2\xE4\xB8\xAD)"); /* 已连接(轮询中) */
        mb_masterPushHint(
            "Modbus\xE4\xB8\xBB\xE7\xAB\x99: "
            "\xE5\xB7\xB2\xE8\xBF\x9E\xE6\x8E\xA5"); /* Modbus主站: 已连接 */
        break;
    case XModbusDevice_ConnectingState: {
        char buf[64];
        int tries = XModbusClient_reconnectAttempts(
                        (XModbusClient*)s_mb.device);
        if (tries > 0)
            snprintf(buf, sizeof(buf),
                     "\xE8\xBF\x9E\xE6\x8E\xA5\xE4\xB8\xAD"
                     "(\xE9\x87\x8D\xE8\xAF\x95\xE7\xAC\xAC%d\xE6\xAC\xA1)",
                     tries); /* 连接中(重试第N次) */
        else
            snprintf(buf, sizeof(buf),
                     "\xE8\xBF\x9E\xE6\x8E\xA5\xE4\xB8\xAD..."); /* 连接中... */
        mb_masterStateText(buf);
        break;
    }
    default: /* UnconnectedState */ {
        char buf[160];
        if (s_mb.pendingReply) {
            XObject_deleteLater((XObject*)s_mb.pendingReply);
            s_mb.pendingReply = NULL;
        }
        if (s_mb.lastErr[0])
            snprintf(buf, sizeof(buf),
                     "\xE6\x96\xAD\xE7\xBA\xBF\xE9\x87\x8D\xE8\xBF\x9E"
                     "\xE4\xB8\xAD: %s", s_mb.lastErr); /* 断线重连中: 原因 */
        else
            snprintf(buf, sizeof(buf),
                     "\xE6\x96\xAD\xE7\xBA\xBF\xE9\x87\x8D\xE8\xBF\x9E"
                     "\xE4\xB8\xAD"); /* 断线重连中 */
        mb_masterStateText(buf);
        if (s_mb.everConnected && !s_mb.failHinted) {
            mb_masterPushHint(
                "Modbus\xE4\xB8\xBB\xE7\xAB\x99: "
                "\xE8\xBF\x9E\xE6\x8E\xA5\xE6\x96\xAD\xE5\xBC\x80,"
                "\xE8\x87\xAA\xE5\x8A\xA8\xE9\x87\x8D\xE8\xBF\x9E\xE4\xB8\xAD");
                /* Modbus主站: 连接断开,自动重连中 */
            s_mb.failHinted = true;
        }
        break;
    }
    }
}

/** @brief 寄存器/IO 配置控件连接态门控（2026-10-24 用户需求）：已连接
 *  时禁改 起始地址/数量/按点数重建 与远程 IO 点数——会话中途改这些会
 *  让轮询/表格/从站所见不一致；断开（stopEngine）解锁。轮询周期与显示
 *  格式不受限（前者在线改周期既有槽安全，后者纯显示）。 */
static void mb_masterSetRegCfgEnabled(bool on)
{
    if (s_mb.irAddrSpin) XWidget_setEnabled((XWidget*)s_mb.irAddrSpin, on);
    if (s_mb.hrAddrSpin) XWidget_setEnabled((XWidget*)s_mb.hrAddrSpin, on);
    if (s_mb.irCountSpin) XWidget_setEnabled((XWidget*)s_mb.irCountSpin, on);
    if (s_mb.hrCountSpin) XWidget_setEnabled((XWidget*)s_mb.hrCountSpin, on);
    if (s_mb.applyIrBtn) XWidget_setEnabled((XWidget*)s_mb.applyIrBtn, on);
    if (s_mb.applyHrBtn) XWidget_setEnabled((XWidget*)s_mb.applyHrBtn, on);
    if (s_mb.inCountSpin) XWidget_setEnabled((XWidget*)s_mb.inCountSpin, on);
    if (s_mb.outCountSpin) XWidget_setEnabled((XWidget*)s_mb.outCountSpin, on);
}

/** @brief 连接/断开按钮槽。 */
static void mb_masterConnectSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    if (s_mb.device) {
        mb_masterStopEngine();
        XPushButton_setText_2(s_mb.connectBtn,
                              "\xE8\xBF\x9E\xE6\x8E\xA5"); /* 连接 */
        mb_masterPushHint(
            "Modbus\xE4\xB8\xBB\xE7\xAB\x99: "
            "\xE5\xB7\xB2\xE6\x96\xAD\xE5\xBC\x80"); /* Modbus主站: 已断开 */
    } else {
        /* 记录远程 IO 点数并重建网格。 */
        s_mb.inCount = s_mb.inCountSpin ? XSpinBox_value(s_mb.inCountSpin) : 8;
        s_mb.outCount = s_mb.outCountSpin
                            ? XSpinBox_value(s_mb.outCountSpin) : 8;
        if (s_mb.inCount > MB_SLAVE_MAX_POINTS) s_mb.inCount = MB_SLAVE_MAX_POINTS;
        if (s_mb.outCount > MB_SLAVE_MAX_POINTS) s_mb.outCount = MB_SLAVE_MAX_POINTS;
        mb_masterRebuildGrids();
        mb_masterStartEngine();
    }
}

/** @brief 主站通道切换槽：TCP/串口参数行（含标签）可见性互换。 */
static void mb_masterChannelSlot(XObject* sender, XVarList* args)
{
    int idx;
    (void)sender; (void)args;
    if (!s_mb.channelCombo) return;
    idx = XComboBox_currentIndex(s_mb.channelCombo);
    if (s_mb.tcpLbl)
        XWidget_setVisible((XWidget*)s_mb.tcpLbl, idx == MB_MASTER_TCP);
    if (s_mb.singleTxCheck)
        XWidget_setVisible((XWidget*)s_mb.singleTxCheck, idx == MB_MASTER_TCP);
    if (s_mb.tcpAddrEdit)
        XWidget_setVisible((XWidget*)s_mb.tcpAddrEdit, idx == MB_MASTER_TCP);
    if (s_mb.tcpPortEdit)
        XWidget_setVisible((XWidget*)s_mb.tcpPortEdit, idx == MB_MASTER_TCP);
    if (s_mb.serialLbl)
        XWidget_setVisible((XWidget*)s_mb.serialLbl, idx == MB_MASTER_RTU);
    if (s_mb.serialNameCombo)
        XWidget_setVisible((XWidget*)s_mb.serialNameCombo,
                           idx == MB_MASTER_RTU);
    if (s_mb.serialBaudCombo)
        XWidget_setVisible((XWidget*)s_mb.serialBaudCombo,
                           idx == MB_MASTER_RTU);
    /* [LayoutRequest 2026-10-20] 显隐重排由框架接管：子控件 setVisible
     * 现已按 Qt 对齐（hide→父布局 invalidate→收口 post LayoutRequest，
     * show→沿可见父链同步激活），本页不再手工 updateGeometry。 */
}

/* ================================================================
 * 页 18：从站（Server）——全宽纵向四段式 2026-10-18
 *         [10-18 二次追加] 滚动条纪律 + 参数行合并 + 重建拆两
 * ================================================================
 * 返回给页堆叠的页根 = scroll（XScrollArea，水平条 AlwaysOff、竖条
 * AsNeeded——全页唯一滚动条）；内容件 = 内容根（root/pageRoot），
 * 宽恒跟随视口（水平跟随不滚）、高=内容首选高（超高由竖滚条承担，
 * widgetResizable(true) 下由框架重排版收口，见整页竖滚区段注）。
 * 内容根条目自上而下：
 *   layRoot(TopToBottom)
 *     ├─ 标题行        「Modbus 从站调试」
 *     ├─ layChannel    参数合并行：通道/监听端口/串口(随通道显隐)/本站地址
 *     ├─ layStart      启动/已停止/写事件/读事件行（页根上部不动）
 *     └─ dataArea      数据区（layData, TopToBottom）恒纵向单列：
 *         ├─ layDiTitle  「输入点 DI」+ 点数 SpinBox + 按点数重建(输入)
 *         │              + DI全开 + DI全关
 *         ├─ diGridHost  DI 圆圈换行铺排（放不下换行往下放一行，宿主
 *         │              宽=列数×单元宽、高=行数×单元高随宽度重算）
 *         ├─ layDoTitle  「输出点 DO」+ 点数 SpinBox + 按点数重建(输出)
 *         │              + 全开 + 全关
 *         ├─ doGridHost  DO 圆圈换行铺排（同上）
 *         ├─ layIrTitle  「输入寄存器 IR」+ 数量 SpinBox(1..256)
 *         │              [10-18 三次追加]
 *         ├─ irTable     IR 表（上下堆叠，见 applyRegGeometry 注释；
 *         │              行数=irCount，满高全展开+列宽自适应铺满）
 *         ├─ layHrTitle  「保持寄存器 HR」+ 数量 SpinBox(1..256)
 *         │              [10-18 三次追加]
 *         └─ hrTable     HR 表（同 irTable 口径，行数=hrCount）
 * 契约要点（逐条落在注释里，防后人改回旧口径）：
 *  1. 子布局只经 setLayout 绑到**控件**上，绝不 addLayout 进已绑控件的
 *     布局（XLayout.c:179-186 会解绑宿主）；行布局内的控件条目不
 *     reparent（C3）——标题行控件/灯格宿主/两表创建时父即 dataArea。
 *  2. 灯格**按索引硬编码槽**（toggled 的 sender 派发不可信，见
 *     mb_slaveSetBitFromArgs 注释）；寄存器编辑框**按 sender 指针反查**
 *     （editingFinished/textChanged 经 XLineEdit 以 self 为发射对象出栈，
 *     XSignalSlot.c:295 派发传发射对象 ⇒ 常驻框的 sender 恒等于该框自身，
 *     本页每框只挂一次、从不叠加；[10-18 三次追加] 行数 1..256 可变后
 *     逐行硬编码槽不可行，改 IR/HR 各一枚共享槽按指针反查行号）。
 *  3. 三个抑制标志的定性不同，见 MbSlave 结构体注释，勿混。
 *  4. server 常驻：停止只断连不销毁 ⇒ 停止期间仍可单机调点位。
 *  5. [滚动条纪律] DI/DO/表格任何子段一律不得出现滚动条：灯格换行
 *     （diScroll/doScroll 壳已删）、表满高全展开+列宽铺满；内容超高
 *     只由 scroll 的竖滚条承担。
 *  6. [10-19 框架编辑器迁移] 寄存器值格改走框架委托编辑器（表级
 *     setItemsEditable+DoubleClicked 触发），常驻挂框/页面侧重摆/
 *     逐框审计整建制退役——编辑器几何/可见性/生命周期由框架视图管理。
 */

static void mb_slaveSyncViewport(void);
static void mb_slaveRebuildGrids(void);
static void mb_slaveApplyRegGeometry(int availW);
static void mb_slaveEchoAll(void);
static XWidget* mb_slaveCreateScroll(XWidget* parent);
/* [10-19 框架编辑器迁移] 寄存器区可调行数；编辑/落库走框架委托编辑器
 * + cellChanged 桥（槽见双击链区域声明）。[2026-10-24] hex=值显示格式。 */
static void mb_slaveMountRegRow(XTableWidget* tbl, int i, int hex);
static void mb_slaveApplyRegCounts(void);

/** @brief 从站数据区：首次建 map 并挂四张单元；其后只调 setValueCount
 *         改容量（**保值**：不重建 map ⇒ 已写入的点位值不丢）。
 *  [根因修复 2026-10-18] 旧实现每次都新建 map + setMap_ref，实测点一次
 *  「按点数重建」或再点一次「启动」，本地写入的灯格/寄存器值全部归零。 */
static void mb_slaveRebuildMap(void)
{
    XModbusDataUnitMap* map;
    XModbusDataUnit* unit;
    if (!s_mbSlave.server) return;
    /* [2026-10-14 键值根修] 四表键必须=真实寄存器类型（processRequest 按
     * FC 推导 type 查表）；结构体 XMemset 清零后键全落 XModbusInvalid=0，
     * 查表恒失配 → 主站所有读请求吃 IllegalDataAddress 异常（请求/错误
     * 同步计数实证）。 */
    s_mbSlave.inEnum = XModbusDiscreteInputs;
    s_mbSlave.outEnum = XModbusCoils;
    s_mbSlave.irEnum = XModbusInputRegisters;
    s_mbSlave.hrEnum = XModbusHoldingRegisters;
    /* 已有单元：只改容量，值保留。[10-18 三次追加] IR/HR 两单元并入同
     * 一保值分支（数量 SpinBox 1..256 变更走这里：setValueCount 等量/
     * 增量重设不重建 map ⇒ 已写入的寄存器值不丢）。
     * [16点读回根修 2026-10-19] DI/DO 两张**位单元不再 resize**：实测
     * XModbusDataUnit_setValueCount 对位类型（XBitArray_resize 路径）的
     * 运行态扩容不生效——首建 8 后 setValueCount(16/24) map 仍按 8 判
     * 界，q≥9 的 FC1/FC2 全吃 IllegalDataAddress（TCP 写出端剥 0x80 位
     * 后线上伪装成「FC+ec 短帧」，主站 16 点轮询即 100% 错误率、显示停
     * 在初始全红；裸客户端 q=8 OK/q=9 起全挂、env 16/24 与运行时点
     * 「按点数重建」两条路径复现一致）。对策：位单元首建即按满容量
     * MB_SLAVE_MAX_POINTS 建足（见下），此后等量 setValueCount 亦无必要
     * ——地址 0..63 常开，「按点数重建」只改 UI/回显口径，map 永不重建
     * ⇒ 保值语义不变；主站按其配置点数读取全有效，超卖点读 0（等价
     * 「未配置点=0」）。寄存器（XVector 路径）扩容实测正常，照旧。 */
    if (s_mbSlave.unitIn && s_mbSlave.unitCoil &&
        s_mbSlave.unitIr && s_mbSlave.unitHr) {
        /* [2026-10-28 数量可归零] 0 行=server 不模拟该区：寄存器单元
         * 直配 0 容量，主站读任何地址都吃 IllegalDataAddress（与真实
         * 「无该寄存器区」设备口径一致，可用于模拟 MT3A 类纯 IO 模块）。
         * 寄存器走 XVector resize，0 容量安全；位区不在本函数改容。 */
        XModbusDataUnit_setValueCount(s_mbSlave.unitIr,
                                      (size_t)s_mbSlave.irCount);
        XModbusDataUnit_setValueCount(s_mbSlave.unitHr,
                                      (size_t)s_mbSlave.hrCount);
        return;
    }
    map = XModbusDataUnitMap_create();
    if (!map) return;
    /* [16点读回根修 2026-10-19] 位单元首建即满容量 64（理由见上方保值
     * 分支注释——位类型运行态扩容不生效，不再依赖）；IR/HR 按当前数量。 */
    unit = XModbusDataUnit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                     XModbusDiscreteInputs, 0,
                                     (size_t)MB_SLAVE_MAX_POINTS);
    if (unit) {
        XMap_insert_base((XMapBase*)map, &s_mbSlave.inEnum, unit);
        XClassDelete(unit); /* map 已深拷贝，临时体即弃（缓存见下方统一取址）。 */
    }
    unit = XModbusDataUnit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                     XModbusCoils, 0,
                                     (size_t)MB_SLAVE_MAX_POINTS);
    if (unit) {
        XMap_insert_base((XMapBase*)map, &s_mbSlave.outEnum, unit);
        XClassDelete(unit);
    }
    unit = XModbusDataUnit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                     XModbusInputRegisters, 0,
                                     (size_t)s_mbSlave.irCount);
    if (unit) {
        XMap_insert_base((XMapBase*)map, &s_mbSlave.irEnum, unit);
        XClassDelete(unit);
    }
    unit = XModbusDataUnit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                     XModbusHoldingRegisters, 0,
                                     (size_t)s_mbSlave.hrCount);
    if (unit) {
        XMap_insert_base((XMapBase*)map, &s_mbSlave.hrEnum, unit);
        XClassDelete(unit);
    }
    /* [2026-10-23 UAF 根修] insert 走 XClass_copy_base 深拷贝：map 自持副本，
     * 上面的临时 unit 已逐个 XClassDelete——旧代码却把这四份**已释放**的
     * 临时指针缓存进 s_mbSlave.unitX，首建后缓存指针全部悬垂。ASAN 实证：
     * 页面 build 首建 → 「按点数重建」路径走上方保值分支，setValueCount
     * (unitIr) 读悬垂指针 heap-use-after-free abort（XModbusDataUnit.c:186
     * ← rebuildMap，ASAN autotest 因此到不了其后的窗口页）。
     * 对策：临时指针只负责 insert，缓存指针在四单元全部落位后按键取
     * map 内部**活体**（取值口径对齐 server 侧 XModbusServer.c:920
     * XMapBase_value_base）——保值分支 setValueCount 改容即改在 server
     * 实际服务的单元上，「不重建 map ⇒ 值保留」的语义才真正成立。
     * 取址放在全部 insert 之后：rb 树节点各自持 pair，不受后续插入搬移。 */
    s_mbSlave.unitIn = (XModbusDataUnit*)XMap_value_base(
                            (XMapBase*)map, &s_mbSlave.inEnum);
    s_mbSlave.unitCoil = (XModbusDataUnit*)XMap_value_base(
                            (XMapBase*)map, &s_mbSlave.outEnum);
    s_mbSlave.unitIr = (XModbusDataUnit*)XMap_value_base(
                            (XMapBase*)map, &s_mbSlave.irEnum);
    s_mbSlave.unitHr = (XModbusDataUnit*)XMap_value_base(
                            (XMapBase*)map, &s_mbSlave.hrEnum);
    XModbusServer_setMap_ref_base(s_mbSlave.server, map); /* Ref: 移交所有权。 */
}

/** @brief server 被销毁/换通道时清缓存指针（避免悬垂）。 */
static void mb_slaveDropUnits(void)
{
    s_mbSlave.unitIn = NULL;
    s_mbSlave.unitCoil = NULL;
    s_mbSlave.unitIr = NULL;
    s_mbSlave.unitHr = NULL;
}

/** @brief 本地单点差量写：灯格翻转 / 编辑框提交的唯一写路径。
 *  [本地-远端防打架 2026-10-18] writeData 尾部无条件发 dataWritten
 *  （XModbusServer.c:942），故必须夹 localWriteSuppress；另「值已相同
 *  则不写」把本地点击的回写量压到 1 格（旧的整列扫描已随灯格方案
 *  删除——那正是「全开数秒后整体掉回 OFF」的根因）。 */
static void mb_slaveSetBit(XModbusRegisterType type, int index, bool want)
{
    uint16_t cur = 0;
    if (!s_mbSlave.server || index < 0) return;
    if (!XModbusServer_data2(s_mbSlave.server, type, (uint16_t)index, &cur))
        return;
    if ((cur != 0) == want) return;
    s_mbSlave.localWriteSuppress = 1;
    XModbusServer_setData2(s_mbSlave.server, type, (uint16_t)index,
                           want ? 1u : 0u);
    s_mbSlave.localWriteSuppress = 0;
}

/** @brief 寄存器值格/地址格提交核心（cellChanged 桥驱动）。
 *  [10-19 框架编辑器迁移] 编辑改走框架委托编辑器（表级
 *  setItemsEditable+缺省 DoubleClicked 触发位，双击出内嵌行编辑框，
 *  回车/失焦提交经基类 setItemText→模型 setData→dataChanged 桥发
 *  cellChanged），本槽即该桥的 demo 侧落库端：
 *  - col==1：十进制 0..65535 解析→写数据区（差量早退）→规范化文本
 *    差量回写（"abc"/越界提交后显示收敛为合法值）；
 *  - col==0：地址列防误改回写（itemsEditable 是视图级开关，两列皆可
 *    双击编辑=Qt 缺省 item flags 语义；地址格被提交后按行号重写正确
 *    文本，地址文本已正确时早退）。
 *  - 本地 IR 保持可写（[R14 2026-10-18] writeData 不判表只读性，FC4
 *    只读是**主站侧**协议约束，与「单机可调」语义一致）。
 *  规范化/地址回写经 XTableWidget_setText 再入本槽：regEchoSuppress
 *  置位早退断环；本地写 map 段用 localWriteSuppress 掐 dataWritten
 *  回声（写事件计数语义=网络写，勿混）。 */
static void mb_slaveRegCellChangedAt(XModbusRegisterType type, int row,
                                     int col);

/** @brief cellChanged 桥两槽（IR/HR 各一枚，表类型编译期写死；
 *  行/列号取自信号载荷，无需逐行硬编码槽）。 */
static void mb_slaveIrCellChanged(XObject* receiver, XVarList* args);
static void mb_slaveHrCellChanged(XObject* receiver, XVarList* args);

/** @brief 值格提交核心实现（语义见前向声明处注释）。 */
static void mb_slaveRegCellChangedAt(XModbusRegisterType type, int row,
                                     int col)
{
    XTableWidget* tbl;
    char buf[12];
    if (!s_mbSlave.server) return;
    if (row < 0 || row >= MB_SLAVE_REG_MAX_ROWS) return;
    tbl = (type == XModbusInputRegisters) ? s_mbSlave.irTable
                                          : s_mbSlave.hrTable;
    if (!tbl) return;
    if (col == 0) {
        /* 地址列防误改回写：文本已正确早退（setText 会再入本槽，靠
         * 差量+suppress 双重断环）。 */
        snprintf(buf, sizeof(buf), "0x%04X", row);
        if (strcmp(xTwTextUtf8(tbl, row, 0), buf) != 0) {
            s_mbSlave.regEchoSuppress = 1;
            xTwSetTextUtf8(tbl, row, 0, buf);
            s_mbSlave.regEchoSuppress = 0;
        }
        return;
    }
    if (col != 1) return;
    {
        const char* text = xTwTextUtf8(tbl, row, 1);
        int hex = (type == XModbusInputRegisters) ? s_mbSlave.irHex
                                                  : s_mbSlave.hrHex;
        long want = mb_regParseText(text, hex);
        uint16_t cur = 0;
        if (want < 0) want = 0;
        if (want > 65535) want = 65535;
        if (!s_mbSlave.regEchoSuppress &&
            XModbusServer_data2(s_mbSlave.server, type, (uint16_t)row,
                                &cur) &&
            cur != (uint16_t)want) {
            s_mbSlave.localWriteSuppress = 1;
            XModbusServer_setData2(s_mbSlave.server, type, (uint16_t)row,
                                   (uint16_t)want);
            s_mbSlave.localWriteSuppress = 0;
        }
        /* 规范化回写（差量）：编辑提交的原始文本（如 "007"/"99999"）
         * 收敛为当前格式口径，与数据区读回一致。 */
        mb_regFormatText(buf, sizeof(buf), (uint16_t)want, hex);
        if (strcmp(xTwTextUtf8(tbl, row, 1), buf) != 0) {
            s_mbSlave.regEchoSuppress = 1;
            xTwSetTextUtf8(tbl, row, 1, buf);
            s_mbSlave.regEchoSuppress = 0;
        }
    }
}

static void mb_slaveIrCellChanged(XObject* receiver, XVarList* args)
{
    int row = -1;
    int col = -1;
    (void)receiver;
    if (!args) return;
    {
        XVarList_args_2(args, int, vr, int, vc);
        row = vr;
        col = vc;
    }
    mb_slaveRegCellChangedAt(XModbusInputRegisters, row, col);
}

static void mb_slaveHrCellChanged(XObject* receiver, XVarList* args)
{
    int row = -1;
    int col = -1;
    (void)receiver;
    if (!args) return;
    {
        XVarList_args_2(args, int, vr, int, vc);
        row = vr;
        col = vc;
    }
    mb_slaveRegCellChangedAt(XModbusHoldingRegisters, row, col);
}

/** @brief 显示格式切换重排（从站版）：按旧格式解析现文本、新格式回写
 *  （regEchoSuppress 断环；数据区不动）。 */
static void mb_slaveRegReformat(XTableWidget* tbl, int oldHex, int newHex)
{
    int rows;
    int i;
    char buf[16];
    if (!tbl || oldHex == newHex) return;
    rows = XTableWidget_rowCount(tbl);
    s_mbSlave.regEchoSuppress = 1;
    for (i = 0; i < rows; ++i) {
        const char* text = xTwTextUtf8(tbl, i, 1);
        long v = mb_regParseText(text, oldHex);
        if (v < 0) v = 0;
        if (v > 0xFFFF) v = 0xFFFF;
        mb_regFormatText(buf, sizeof(buf), (uint16_t)v, newHex);
        if (!text || strcmp(text, buf) != 0)
            xTwSetTextUtf8(tbl, i, 1, buf);
    }
    s_mbSlave.regEchoSuppress = 0;
}

/* 显示格式切换槽（activated；重排现表 + 回显/编辑解析随新格式）。 */
static void mb_slaveIrFmtSlot(XObject* sender, XVarList* args)
{
    int old = s_mbSlave.irHex;
    (void)sender; (void)args;
    s_mbSlave.irHex = !(s_mbSlave.irFmtCombo &&
                        XComboBox_currentIndex(s_mbSlave.irFmtCombo) == 1);
    mb_slaveRegReformat(s_mbSlave.irTable, old, s_mbSlave.irHex);
}

static void mb_slaveHrFmtSlot(XObject* sender, XVarList* args)
{
    int old = s_mbSlave.hrHex;
    (void)sender; (void)args;
    s_mbSlave.hrHex = !(s_mbSlave.hrFmtCombo &&
                        XComboBox_currentIndex(s_mbSlave.hrFmtCombo) == 1);
    mb_slaveRegReformat(s_mbSlave.hrTable, old, s_mbSlave.hrHex);
}

/** @brief 四组全刷回显（数据区→控件）：DI/DO 灯格 + IR/HR 编辑框。
 *  [四区同屏 2026-10-18] 下拉互斥切换已删 ⇒ 主站写来的变化四组全刷。
 *  两个 echoSuppress 是**防御性冗余**：灯格侧 setChecked 同值早退不
 *  emit（XAbstractButton.c:597-601）且槽内差量判断必然早退；编辑框侧
 *  程序化 setText 根本不发 editingFinished。保留只为双保险。 */
static void mb_slaveEchoAll(void)
{
    int i;
    if (!s_mbSlave.server) return;
    s_mbSlave.bitEchoSuppress = 1;
    for (i = 0; i < s_mbSlave.inCount && i < MB_SLAVE_MAX_POINTS; ++i) {
        uint16_t v = 0;
        if (s_mbSlave.diCells[i] &&
            XModbusServer_data2(s_mbSlave.server, s_mbSlave.inEnum,
                                (uint16_t)i, &v))
            XAbstractButton_setChecked((XAbstractButton*)s_mbSlave.diCells[i],
                                       v != 0);
    }
    for (i = 0; i < s_mbSlave.outCount && i < MB_SLAVE_MAX_POINTS; ++i) {
        uint16_t v = 0;
        if (s_mbSlave.doCells[i] &&
            XModbusServer_data2(s_mbSlave.server, s_mbSlave.outEnum,
                                (uint16_t)i, &v))
            XAbstractButton_setChecked((XAbstractButton*)s_mbSlave.doCells[i],
                                       v != 0);
    }
    s_mbSlave.bitEchoSuppress = 0;
    s_mbSlave.regEchoSuppress = 1;
    /* [10-19 框架编辑器迁移] 回显单路：统一写值列**文本 item**——
     * 值格无常驻框；框架编辑器开着时 Qt 同语义（数据变化不回写编辑器，
     * 提交以编辑器内容为准）。 */
    /* [差量回显 2026-10-30] 寄存器区（IR/HR）改「值变了才写」：原实现
     * 每帧对**全部**行重设 item（每格 new 一个 XString + 触发表格重排），
     * 而写事件在 485 高频轮询下密发 ⇒ 表格被反复整体重绘，挤占主循环，
     * 表现为「连续快速请求后会卡一下」（真机 strace 实证：板端 X11 提交
     * 45 次/秒、p90 间隔 14ms、最大 1330ms）。同值早退不产生脏区，代价
     * 归零；仅真正变化的格子才 setItem。 */
    for (i = 0; i < s_mbSlave.irCount && i < MB_SLAVE_REG_MAX_ROWS; ++i) {
        uint16_t v = 0;
        char text[12];
        if (!XModbusServer_data2(s_mbSlave.server, s_mbSlave.irEnum,
                                 (uint16_t)i, &v))
            continue;
        mb_regFormatText(text, sizeof(text), v, s_mbSlave.irHex);
        {
            const char* cur = xTwTextUtf8(s_mbSlave.irTable, i, 1);
            if (cur && strcmp(cur, text) == 0) continue;  /* 值未变 ⇒ 不产生脏区。 */
            xTwSetTextUtf8(s_mbSlave.irTable, i, 1, text);
        }
    }
    for (i = 0; i < s_mbSlave.hrCount && i < MB_SLAVE_REG_MAX_ROWS; ++i) {
        uint16_t v = 0;
        char text[12];
        if (!XModbusServer_data2(s_mbSlave.server, s_mbSlave.hrEnum,
                                 (uint16_t)i, &v))
            continue;
        mb_regFormatText(text, sizeof(text), v, s_mbSlave.hrHex);
        {
            const char* cur = xTwTextUtf8(s_mbSlave.hrTable, i, 1);
            if (cur && strcmp(cur, text) == 0) continue;
            xTwSetTextUtf8(s_mbSlave.hrTable, i, 1, text);
        }
    }
    s_mbSlave.regEchoSuppress = 0;
}

/** @brief 从站事件计数行刷新（写事件 + 读事件，同一枚标签内并排）。
 *  [合并标签 2026-10-30] 初版把读事件做成独立标签与写事件并排，但紧凑档
 *  （页可用宽<800）整行 layStart 翻纵向 ⇒ 两计数变成上下叠，不是「边上」。
 *  合并为一枚标签后两段文本恒在同一行内左右相邻，任何档位都满足「写事件
 *  计数边上就是读事件计数」，且不新增控件条目。 */
static void mb_slaveRefreshEventStats(void)
{
    if (!s_mbSlave.statLabel) return;
    {
        char buf[96];
        snprintf(buf, sizeof(buf),
                 "\xE5\x86\x99\xE4\xBA\x8B\xE4\xBB\xB6: %u  "
                 "\xE8\xAF\xBB\xE4\xBA\x8B\xE4\xBB\xB6: %u",
                 s_mbSlave.writeEvents, s_mbSlave.readEvents);
                 /* 写事件: n  读事件: n */
        XLabel_setText_2(s_mbSlave.statLabel, buf);
    }
}

/** @brief 从站写事件（主站改写数据区）：计数 + 四区回显。 */
static void mb_slaveOnDataWritten(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    /* [语义修正 2026-10-18] **先**查本地写抑制**再**计数：writeData 对
     * 本端 setData2 与远端网络写都会发 dataWritten（XModbusServer.c:942
     * 无条件发），若先计数，build 期回显/重建等内部 map 操作也会 +N，
     * 计数器语义变成「写事件」而非「网络写事件」（评审⑥：启动即 3、
     * 按点数重建再 +3）。抑制期内=本端写：不计数、也不回显。 */
    if (s_mbSlave.localWriteSuppress) return;
    ++s_mbSlave.writeEvents;
    mb_slaveRefreshEventStats();
    mb_slaveEchoAll();
}

/** @brief 从站读事件（主站读数据区）：计数 + 上屏。[10-30 用户追加]
 *  口径=**网络读事件**：框架在 XModbusServer.processRequest 内处理
 *  FC01/FC02/FC03/FC04 取数成功后发 dataRead 信号（XModbusServer.c 读
 *  分支），本地回显读（XModbusServer_data2 → readData）不经该路径 ⇒
 *  不计入，与写事件的 localWriteSuppress 同口径（否则回显自读会把计数
 *  刷成幽灵数）。
 *  与写事件一致：计数不随「启动/停止」复位（页重建时归零）。 */
static void mb_slaveOnDataRead(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    ++s_mbSlave.readEvents;
    mb_slaveRefreshEventStats();
}

/** @brief 灯格翻转：按「索引硬编码」槽派发。
 *  [根因 2026-10-18] 本框架把 slot 作为**接收者侧**连接登记后，派发时传
 *  给槽的 sender 并非发射方自身——实测点 DO 灯格，mb_slaveLampToggled 收
 *  到的 sender 是**页根**（geometry=12,8 792x598 = pageRoot，vtable 也不是
 *  MbSwLamp），故「按 sender 指针反查行号」永远查不到 ⇒ 本地点灯/编辑
 *  一律写不进数据区（评审④/③ 的现象）。页 17 的 DO 灯格早就用
 *  mb_masterDoSlot0..15 逐点槽绕开了这一点，本页改为同一写法：
 *  一格一个槽、行号编译期写死，sender 是什么都不影响。 */
static void mb_slaveSetBitFromArgs(XModbusRegisterType type, int index,
                                   XVarList* args)
{
    bool on = false;
    if (args) {
        XVarList_args_1(args, bool, checked);
        on = checked;
    }
    mb_slaveSetBit(type, index, on);
}

#define MB_SLAVE_DI_SLOT(n) \
    static void mb_slaveLampDiSlot##n(XObject* s, XVarList* a) \
    { (void)s; mb_slaveSetBitFromArgs(XModbusDiscreteInputs, n, a); }
#define MB_SLAVE_DO_SLOT(n) \
    static void mb_slaveLampDoSlot##n(XObject* s, XVarList* a) \
    { (void)s; mb_slaveSetBitFromArgs(XModbusCoils, n, a); }

MB_SLAVE_DI_SLOT(0)  MB_SLAVE_DI_SLOT(1)  MB_SLAVE_DI_SLOT(2)
MB_SLAVE_DI_SLOT(3)  MB_SLAVE_DI_SLOT(4)  MB_SLAVE_DI_SLOT(5)
MB_SLAVE_DI_SLOT(6)  MB_SLAVE_DI_SLOT(7)  MB_SLAVE_DI_SLOT(8)
MB_SLAVE_DI_SLOT(9)  MB_SLAVE_DI_SLOT(10) MB_SLAVE_DI_SLOT(11)
MB_SLAVE_DI_SLOT(12) MB_SLAVE_DI_SLOT(13) MB_SLAVE_DI_SLOT(14)
MB_SLAVE_DI_SLOT(15) MB_SLAVE_DI_SLOT(16) MB_SLAVE_DI_SLOT(17)
MB_SLAVE_DI_SLOT(18) MB_SLAVE_DI_SLOT(19) MB_SLAVE_DI_SLOT(20)
MB_SLAVE_DI_SLOT(21) MB_SLAVE_DI_SLOT(22) MB_SLAVE_DI_SLOT(23)
MB_SLAVE_DI_SLOT(24) MB_SLAVE_DI_SLOT(25) MB_SLAVE_DI_SLOT(26)
MB_SLAVE_DI_SLOT(27) MB_SLAVE_DI_SLOT(28) MB_SLAVE_DI_SLOT(29)
MB_SLAVE_DI_SLOT(30) MB_SLAVE_DI_SLOT(31) MB_SLAVE_DI_SLOT(32)
MB_SLAVE_DI_SLOT(33) MB_SLAVE_DI_SLOT(34) MB_SLAVE_DI_SLOT(35)
MB_SLAVE_DI_SLOT(36) MB_SLAVE_DI_SLOT(37) MB_SLAVE_DI_SLOT(38)
MB_SLAVE_DI_SLOT(39) MB_SLAVE_DI_SLOT(40) MB_SLAVE_DI_SLOT(41)
MB_SLAVE_DI_SLOT(42) MB_SLAVE_DI_SLOT(43) MB_SLAVE_DI_SLOT(44)
MB_SLAVE_DI_SLOT(45) MB_SLAVE_DI_SLOT(46) MB_SLAVE_DI_SLOT(47)
MB_SLAVE_DI_SLOT(48) MB_SLAVE_DI_SLOT(49) MB_SLAVE_DI_SLOT(50)
MB_SLAVE_DI_SLOT(51) MB_SLAVE_DI_SLOT(52) MB_SLAVE_DI_SLOT(53)
MB_SLAVE_DI_SLOT(54) MB_SLAVE_DI_SLOT(55) MB_SLAVE_DI_SLOT(56)
MB_SLAVE_DI_SLOT(57) MB_SLAVE_DI_SLOT(58) MB_SLAVE_DI_SLOT(59)
MB_SLAVE_DI_SLOT(60) MB_SLAVE_DI_SLOT(61) MB_SLAVE_DI_SLOT(62)
MB_SLAVE_DI_SLOT(63)

MB_SLAVE_DO_SLOT(0)  MB_SLAVE_DO_SLOT(1)  MB_SLAVE_DO_SLOT(2)
MB_SLAVE_DO_SLOT(3)  MB_SLAVE_DO_SLOT(4)  MB_SLAVE_DO_SLOT(5)
MB_SLAVE_DO_SLOT(6)  MB_SLAVE_DO_SLOT(7)  MB_SLAVE_DO_SLOT(8)
MB_SLAVE_DO_SLOT(9)  MB_SLAVE_DO_SLOT(10) MB_SLAVE_DO_SLOT(11)
MB_SLAVE_DO_SLOT(12) MB_SLAVE_DO_SLOT(13) MB_SLAVE_DO_SLOT(14)
MB_SLAVE_DO_SLOT(15) MB_SLAVE_DO_SLOT(16) MB_SLAVE_DO_SLOT(17)
MB_SLAVE_DO_SLOT(18) MB_SLAVE_DO_SLOT(19) MB_SLAVE_DO_SLOT(20)
MB_SLAVE_DO_SLOT(21) MB_SLAVE_DO_SLOT(22) MB_SLAVE_DO_SLOT(23)
MB_SLAVE_DO_SLOT(24) MB_SLAVE_DO_SLOT(25) MB_SLAVE_DO_SLOT(26)
MB_SLAVE_DO_SLOT(27) MB_SLAVE_DO_SLOT(28) MB_SLAVE_DO_SLOT(29)
MB_SLAVE_DO_SLOT(30) MB_SLAVE_DO_SLOT(31) MB_SLAVE_DO_SLOT(32)
MB_SLAVE_DO_SLOT(33) MB_SLAVE_DO_SLOT(34) MB_SLAVE_DO_SLOT(35)
MB_SLAVE_DO_SLOT(36) MB_SLAVE_DO_SLOT(37) MB_SLAVE_DO_SLOT(38)
MB_SLAVE_DO_SLOT(39) MB_SLAVE_DO_SLOT(40) MB_SLAVE_DO_SLOT(41)
MB_SLAVE_DO_SLOT(42) MB_SLAVE_DO_SLOT(43) MB_SLAVE_DO_SLOT(44)
MB_SLAVE_DO_SLOT(45) MB_SLAVE_DO_SLOT(46) MB_SLAVE_DO_SLOT(47)
MB_SLAVE_DO_SLOT(48) MB_SLAVE_DO_SLOT(49) MB_SLAVE_DO_SLOT(50)
MB_SLAVE_DO_SLOT(51) MB_SLAVE_DO_SLOT(52) MB_SLAVE_DO_SLOT(53)
MB_SLAVE_DO_SLOT(54) MB_SLAVE_DO_SLOT(55) MB_SLAVE_DO_SLOT(56)
MB_SLAVE_DO_SLOT(57) MB_SLAVE_DO_SLOT(58) MB_SLAVE_DO_SLOT(59)
MB_SLAVE_DO_SLOT(60) MB_SLAVE_DO_SLOT(61) MB_SLAVE_DO_SLOT(62)
MB_SLAVE_DO_SLOT(63)

static XSlotFunc1 const kDiLampSlots[MB_SLAVE_MAX_POINTS] = {
    mb_slaveLampDiSlot0,  mb_slaveLampDiSlot1,  mb_slaveLampDiSlot2,
    mb_slaveLampDiSlot3,  mb_slaveLampDiSlot4,  mb_slaveLampDiSlot5,
    mb_slaveLampDiSlot6,  mb_slaveLampDiSlot7,  mb_slaveLampDiSlot8,
    mb_slaveLampDiSlot9,  mb_slaveLampDiSlot10, mb_slaveLampDiSlot11,
    mb_slaveLampDiSlot12, mb_slaveLampDiSlot13, mb_slaveLampDiSlot14,
    mb_slaveLampDiSlot15, mb_slaveLampDiSlot16, mb_slaveLampDiSlot17,
    mb_slaveLampDiSlot18, mb_slaveLampDiSlot19, mb_slaveLampDiSlot20,
    mb_slaveLampDiSlot21, mb_slaveLampDiSlot22, mb_slaveLampDiSlot23,
    mb_slaveLampDiSlot24, mb_slaveLampDiSlot25, mb_slaveLampDiSlot26,
    mb_slaveLampDiSlot27, mb_slaveLampDiSlot28, mb_slaveLampDiSlot29,
    mb_slaveLampDiSlot30, mb_slaveLampDiSlot31, mb_slaveLampDiSlot32,
    mb_slaveLampDiSlot33, mb_slaveLampDiSlot34, mb_slaveLampDiSlot35,
    mb_slaveLampDiSlot36, mb_slaveLampDiSlot37, mb_slaveLampDiSlot38,
    mb_slaveLampDiSlot39, mb_slaveLampDiSlot40, mb_slaveLampDiSlot41,
    mb_slaveLampDiSlot42, mb_slaveLampDiSlot43, mb_slaveLampDiSlot44,
    mb_slaveLampDiSlot45, mb_slaveLampDiSlot46, mb_slaveLampDiSlot47,
    mb_slaveLampDiSlot48, mb_slaveLampDiSlot49, mb_slaveLampDiSlot50,
    mb_slaveLampDiSlot51, mb_slaveLampDiSlot52, mb_slaveLampDiSlot53,
    mb_slaveLampDiSlot54, mb_slaveLampDiSlot55, mb_slaveLampDiSlot56,
    mb_slaveLampDiSlot57, mb_slaveLampDiSlot58, mb_slaveLampDiSlot59,
    mb_slaveLampDiSlot60, mb_slaveLampDiSlot61, mb_slaveLampDiSlot62,
    mb_slaveLampDiSlot63
};
static XSlotFunc1 const kDoLampSlots[MB_SLAVE_MAX_POINTS] = {
    mb_slaveLampDoSlot0,  mb_slaveLampDoSlot1,  mb_slaveLampDoSlot2,
    mb_slaveLampDoSlot3,  mb_slaveLampDoSlot4,  mb_slaveLampDoSlot5,
    mb_slaveLampDoSlot6,  mb_slaveLampDoSlot7,  mb_slaveLampDoSlot8,
    mb_slaveLampDoSlot9,  mb_slaveLampDoSlot10, mb_slaveLampDoSlot11,
    mb_slaveLampDoSlot12, mb_slaveLampDoSlot13, mb_slaveLampDoSlot14,
    mb_slaveLampDoSlot15, mb_slaveLampDoSlot16, mb_slaveLampDoSlot17,
    mb_slaveLampDoSlot18, mb_slaveLampDoSlot19, mb_slaveLampDoSlot20,
    mb_slaveLampDoSlot21, mb_slaveLampDoSlot22, mb_slaveLampDoSlot23,
    mb_slaveLampDoSlot24, mb_slaveLampDoSlot25, mb_slaveLampDoSlot26,
    mb_slaveLampDoSlot27, mb_slaveLampDoSlot28, mb_slaveLampDoSlot29,
    mb_slaveLampDoSlot30, mb_slaveLampDoSlot31, mb_slaveLampDoSlot32,
    mb_slaveLampDoSlot33, mb_slaveLampDoSlot34, mb_slaveLampDoSlot35,
    mb_slaveLampDoSlot36, mb_slaveLampDoSlot37, mb_slaveLampDoSlot38,
    mb_slaveLampDoSlot39, mb_slaveLampDoSlot40, mb_slaveLampDoSlot41,
    mb_slaveLampDoSlot42, mb_slaveLampDoSlot43, mb_slaveLampDoSlot44,
    mb_slaveLampDoSlot45, mb_slaveLampDoSlot46, mb_slaveLampDoSlot47,
    mb_slaveLampDoSlot48, mb_slaveLampDoSlot49, mb_slaveLampDoSlot50,
    mb_slaveLampDoSlot51, mb_slaveLampDoSlot52, mb_slaveLampDoSlot53,
    mb_slaveLampDoSlot54, mb_slaveLampDoSlot55, mb_slaveLampDoSlot56,
    mb_slaveLampDoSlot57, mb_slaveLampDoSlot58, mb_slaveLampDoSlot59,
    mb_slaveLampDoSlot60, mb_slaveLampDoSlot61, mb_slaveLampDoSlot62,
    mb_slaveLampDoSlot63
};


/** @brief 输出全开/全关（从站侧）：本地数据区逐点差量写。
 *  [sender 不可信 2026-10-18] 原实现用 `sender == allOnBtn` 判方向——与灯格
 *  同源的缺陷（槽收到的 sender 不是按钮本身），实测该判别恒为假 ⇒ 全开被
 *  当成全关。改为两个**互不相似**的槽，方向写死在编译期。 */
static void mb_slaveDoSetAll(bool on)
{
    int i;
    if (!s_mbSlave.server) return;
    s_mbSlave.bitEchoSuppress = 1;
    for (i = 0; i < s_mbSlave.outCount && i < MB_SLAVE_MAX_POINTS; ++i)
        if (s_mbSlave.doCells[i])
            XAbstractButton_setChecked((XAbstractButton*)s_mbSlave.doCells[i],
                                       on);
    s_mbSlave.bitEchoSuppress = 0;
    for (i = 0; i < s_mbSlave.outCount && i < MB_SLAVE_MAX_POINTS; ++i)
        if (s_mbSlave.doCells[i])
            mb_slaveSetBit(XModbusCoils, i, on);
}

static void mb_slaveAllOnSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    mb_slaveDoSetAll(true);
}

static void mb_slaveAllOffSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    mb_slaveDoSetAll(false);
}

/** @brief 输入全开/全关（从站侧）：与 mb_slaveDoSetAll 完全对称，目标
 *  换成 DiscreteInputs（[全宽纵向四段式 2026-10-18] DI 标题行新增「DI
 *  全开/全关」）。先 setChecked 再逐点 mb_slaveSetBit（localWriteSuppress
 *  包住 setData2，掐断 dataWritten 回声——防打架机制原样保留）。 */
static void mb_slaveDiSetAll(bool on)
{
    int i;
    if (!s_mbSlave.server) return;
    s_mbSlave.bitEchoSuppress = 1;
    for (i = 0; i < s_mbSlave.inCount && i < MB_SLAVE_MAX_POINTS; ++i)
        if (s_mbSlave.diCells[i])
            XAbstractButton_setChecked((XAbstractButton*)s_mbSlave.diCells[i],
                                       on);
    s_mbSlave.bitEchoSuppress = 0;
    for (i = 0; i < s_mbSlave.inCount && i < MB_SLAVE_MAX_POINTS; ++i)
        mb_slaveSetBit(XModbusDiscreteInputs, i, on);
}

static void mb_slaveDiAllOnSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    mb_slaveDiSetAll(true);
}

static void mb_slaveDiAllOffSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    mb_slaveDiSetAll(false);
}

/** @brief 初始化一行寄存器行（地址+值两格文本 item）。
 *  [10-19 框架编辑器迁移] 值格不再常驻挂 XLineEdit——观察态两格皆纯
 *  文本（观感对齐主站/Qt：平时无编辑框）；编辑走框架委托编辑器（表级
 *  setItemsEditable+缺省 DoubleClicked 触发位，双击出内嵌行编辑框，
 *  回车/失焦提交经模型 dataChanged 桥发 cellChanged 落库，见
 *  mb_slaveRegCellChangedAt）。build 期 0..N 与「数量 SpinBox 扩容
 *  补行」共用同一初始化；新行值随 applyRegCounts 尾部 echoAll 从 map
 *  回显（已填值不丢）。 */
static void mb_slaveMountRegRow(XTableWidget* tbl, int i, int hex)
{
    char addr[12];
    char val[12];
    XTableWidgetItem* item;
    if (!tbl || i < 0 || i >= MB_SLAVE_REG_MAX_ROWS) return;
    snprintf(addr, sizeof(addr), "0x%04X", i);
    item = XTableWidgetItem_create_utf8(addr, XTableWidgetItem_Type);
    /* 对齐 Qt：地址列只读——item 级 flags 去 ItemIsEditable。 */
    if (item)
        XTableWidgetItem_setFlags(item,
            XItemFlag_ItemIsSelectable | XItemFlag_ItemIsEnabled);
    XTableWidget_setItem(tbl, i, 0, item);
    mb_regFormatText(val, sizeof(val), 0, hex); /* 初值 0 按当前格式。 */
    XTableWidget_setItem(tbl, i, 1,
        XTableWidgetItem_create_utf8(val, XTableWidgetItem_Type));
}

/** @brief 建一张寄存器表（2 列 × 当前行数，观察态纯文本）。
 *  [10-19 框架编辑器迁移] 观察态纯文本 + cellChanged→落库槽（
 *  changedSlot 编译期定 IR/HR）。
 *  [常驻挂载 2026-10-18→已退役] 行数变化仍走 mb_slaveApplyRegCounts
 *  （扩容补行/收缩缩表），不整表重建。
 *  [10-18 三次追加] IR/HR 标识由**段标题行**承载（layIrTitle/layHrTitle）；
 *  表头口径随双击编辑更新为「值(双击编辑/回车生效)」。
 *  [主站 IR 只读 2026-10-29 用户裁定] writable=false 时表级编辑门禁
 *  关闭（m_itemsEditable=false）：双击/F2/Enter/任意键四条编辑入口全
 *  由 XAbstractItemView_edit 的 ShouldEdit 门禁拦下，值格不进编辑器、
 *  不弹屏幕键盘、不产生 FC6 写。Modbus 协议上输入寄存器只读（只由
 *  FC4 读），该表恒为模块回读的观察面。协议层另有兜底：客户端
 *  buildWriteRequest 只接受 Coils/HoldingRegisters，IR 写单元本就返
 *  回 NULL，此处把不可写语义前移到用户可见面。 */
static void mb_slaveBuildRegTable(XWidget* parent, XTableWidget** outTable,
                                  int rowCount, XObject* receiver,
                                  int hex, XSlotFunc1 changedSlot,
                                  int writable)
{
    /* [竖屏适配 2026-10-25] 表头取全称常量（宽档口径）；紧凑档由
     * mb_regTablesApplyTier 在翻档时换短称「值(双击编辑)」。 */
    XTableWidget* tbl;
    int i;
    if (!parent || !outTable || !receiver || !changedSlot) return;
    if (rowCount < 1) rowCount = 1;
    if (rowCount > MB_SLAVE_REG_MAX_ROWS) rowCount = MB_SLAVE_REG_MAX_ROWS;
    tbl = XTableWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, parent, 0);
    if (!tbl) return;
    XTableWidget_setColumnCount(tbl, 2);
    /* 只读表（主站 IR）初装表头直接取无「双击编辑」字样的一版，
     * 免得建表到首次翻档之间短暂显示可编辑口径。 */
    XTableWidget_setHorizontalHeaderLabels(
        tbl, writable ? kMbRegHeadWide : kMbRegHeadReadOnly, 2);
    XTableWidget_setRowCount(tbl, rowCount);
    /* [1019 晨 用户指令·表格零滚动条] 同主站寄存器表:AlwaysOff,
     * 尺寸自适应交由布局容器(表满高全展开,滚动壳纪律不变)。 */
    XAbstractScrollArea_setVerticalScrollBarPolicy(
        (XAbstractScrollArea*)tbl, XScrollBarPolicy_AlwaysOff);
    XAbstractScrollArea_setHorizontalScrollBarPolicy(
        (XAbstractScrollArea*)tbl, XScrollBarPolicy_AlwaysOff);
    for (i = 0; i < rowCount; ++i)
        mb_slaveMountRegRow(tbl, i, hex);
    XAbstractItemView_setItemsEditable(&tbl->m_base.m_base,
                                       writable ? true : false);
    XObject_connect((XObject*)tbl,
                      (size_t)XTableWidget_cellChanged_signal(
                          (XTableWidget*)NULL),
                      receiver, changedSlot,
                      XConnectionType_Direct);
    XWidget_show((XWidget*)tbl);
    *outTable = tbl;
}

/** @brief 灯格重建：DI/DO 各按「可见列数=段宽/单元宽」**换行铺排**。
 *  [10-18 二次追加·滚动条纪律] 旧「单行横排 + 横向滚动壳」删除——放不下
 *  换行往下放一行（对标主站页 IO 网格 (i%cols,i/cols) 换行口径
 *  ：1369-1385），宿主宽=列数×单元宽、高=行数×单元高随宽度重算；超高
 *  部分由整页竖滚区承担，DI/DO 子段不出滚动条。列数由 syncViewport
 *  解算（宽度驱动），点数由 SpinBox/重建按钮驱动，两者任一变化才重建。
 *  [R2 2026-10-18] 宿主仍须显式定尺**外加显式 sizeHint**：裸 XWidget 的
 *  sizeHint 初值 (-1,-1)（XWidget.c:3612）在布局度量里回退成 0（C7）；
 *  宿主作为 layData 条目参与「内容根首选高」求和（整页竖滚的内容高
 *  依赖该合计），不定 hint 会把内容首选高算矮。 */
static void mb_slaveRebuildGrids(void)
{
    int i;
    int cols;
    int diRows;
    int doRows;
    /* [竖屏适配 2026-10-25] 纵距随档位：紧凑档 44（控件实高 40 达触控
     * 下限，灯格是可点翻转目标），宽档 22 维持桌面现状。 */
    int pitch = mb_cellPitchH(s_mbSlave.compact);
    if (!s_mbSlave.diGridHost || !s_mbSlave.doGridHost) return;
    for (i = 0; i < MB_SLAVE_MAX_POINTS; ++i) {
        if (s_mbSlave.diCells[i]) {
            XClassDelete((XClass*)s_mbSlave.diCells[i]);
            s_mbSlave.diCells[i] = NULL;
        }
        if (s_mbSlave.doCells[i]) {
            XClassDelete((XClass*)s_mbSlave.doCells[i]);
            s_mbSlave.doCells[i] = NULL;
        }
    }
    /* 行数=ceil(点数/列数)；0 点时保一行兜底（布局里裸宿主 0 高会被
     * 度量回退成不可见）。宽/高与显式 sizeHint 同步落，见函数头注释。 */
    cols = s_mbSlave.gridCols > 0 ? s_mbSlave.gridCols : 1;
    diRows = (s_mbSlave.inCount + cols - 1) / cols;
    doRows = (s_mbSlave.outCount + cols - 1) / cols;
    if (diRows < 1) diRows = 1;
    if (doRows < 1) doRows = 1;
    {
        XSize hint;
        XWidget_setFixedWidth(s_mbSlave.diGridHost, cols * MB_CELL_W);
        XWidget_setFixedHeight(s_mbSlave.diGridHost, diRows * pitch);
        XSize_init(&hint, cols * MB_CELL_W, diRows * pitch);
        XWidget_setSizeHint(s_mbSlave.diGridHost, &hint);
        XWidget_setFixedWidth(s_mbSlave.doGridHost, cols * MB_CELL_W);
        XWidget_setFixedHeight(s_mbSlave.doGridHost, doRows * pitch);
        XSize_init(&hint, cols * MB_CELL_W, doRows * pitch);
        XWidget_setSizeHint(s_mbSlave.doGridHost, &hint);
    }
    for (i = 0; i < s_mbSlave.inCount && i < MB_SLAVE_MAX_POINTS; ++i) {
        MbSwLamp* cell = (MbSwLamp*)XMalloc_System(sizeof(MbSwLamp));
        if (!cell) break;
        MbSwLamp_init(cell, s_mbSlave.diGridHost, i, "DI");
        XWidget_setGeometry((XWidget*)cell,
                            (i % cols) * MB_CELL_W,
                            (i / cols) * pitch,
                            MB_CELL_W - 4, pitch - 4);
        XObject_connect((XObject*)cell,
                          (size_t)XAbstractButton_toggled_signal(
                              (XAbstractButton*)cell, false),
                          (XObject*)s_mbSlave.root, kDiLampSlots[i],
                          XConnectionType_Direct);
        s_mbSlave.diCells[i] = cell;
    }
    for (i = 0; i < s_mbSlave.outCount && i < MB_SLAVE_MAX_POINTS; ++i) {
        MbSwLamp* cell = (MbSwLamp*)XMalloc_System(sizeof(MbSwLamp));
        if (!cell) break;
        MbSwLamp_init(cell, s_mbSlave.doGridHost, i, "DO");
        XWidget_setGeometry((XWidget*)cell,
                            (i % cols) * MB_CELL_W,
                            (i / cols) * pitch,
                            MB_CELL_W - 4, pitch - 4);
        XObject_connect((XObject*)cell,
                          (size_t)XAbstractButton_toggled_signal(
                              (XAbstractButton*)cell, false),
                          (XObject*)s_mbSlave.root, kDoLampSlots[i],
                          XConnectionType_Direct);
        s_mbSlave.doCells[i] = cell;
    }
}

/** @brief 单表列宽重摆：地址:值 = 45%:55%（表宽变化时差量同步列宽）。 */
static void mb_slaveApplyRegColWidths(XTableWidget* tbl, int w)
{
    int addrW;
    if (!tbl) return;
    if (w <= 0) w = XWidget_width((XWidget*)tbl);
    if (w <= 0) w = MB_REG_MIN_COL_W;
    /* 行号列（XTW_HEADER_W=40）也占表宽，必须先扣掉，否则 45%/55% 的
     * 地址/值切分会把值列挤出可视区（实测值列被裁、表内出横滚条）。 */
    {
        /* [B7 2026-11-18] 行号列宽事实源迁到基类：走公开 getter
         * （XTableWidget 不再有 m_headerWidth 镜像字段）。 */
        int gutter = XTableView_verticalHeaderWidth(&tbl->m_base);
        int body = w - gutter;
        if (body < 20) body = 20;
        addrW = body * 45 / 100;
        if (addrW < 30) addrW = 30;
        XTableView_setColumnWidth(&tbl->m_base, 0, addrW);
        XTableView_setColumnWidth(&tbl->m_base, 1, body - addrW);
    }
}


/** @brief 寄存器表几何：IR/HR **上下堆叠**平铺进 layData，满高全展开。
 *  @details [上下堆叠而非并排的理由 2026-10-18] 并排各占一半须引入水平
 *           中间容器 + 两层嵌套布局，且本框架实测 XTableWidget 在盒式
 *           布局条目里不贡献可分配宽（旧宽档 irTable/hrTable 宽恒 0 的
 *           实测口径），每表还得按列容器宽定尺——几何链长、坑位多。
 *           上下堆叠把两表直接平铺进 layData（每层只有「控件+自己的
 *           布局」一跳），表宽直接 = dataArea 宽，与既有「定尺 +
 *           invalidate + activate + setGeometry」套路完全同构，实现最简。
 *           [10-18 二次追加·滚动条纪律] 旧「两遍法按视口余高对半」删除：
 *           表不再抢视口高度，高度恒= 水平表头高 + 16×统一行高（16 行
 *           全展开、行数 16 不变），垂直超出由整页竖滚区承担；表内无
 *           内容溢出 ⇒ 不出竖滚条，列宽仍按 地址:值=45:55 差量同步铺满
 *           表宽（行号列先扣）⇒ 不出横滚条。 */
static void mb_slaveApplyRegGeometry(int availW)
{
    XTableWidget* tabs[2];
    int i;
    int w;
    int h;
    tabs[0] = s_mbSlave.irTable;
    tabs[1] = s_mbSlave.hrTable;
    if (!tabs[0] && !tabs[1]) return;
    w = availW > 0 ? availW : MB_SLAVE_MIN_AVAIL_W;
    if (w < MB_REG_MIN_COL_W) w = MB_REG_MIN_COL_W;
    for (i = 0; i < 2; ++i) {
        int rows;
        if (!tabs[i]) continue;
        /* 满高 = 水平表头高 + 当前行数×统一行高（[10-18 三次追加] 行数
         * = irCount/hrCount 可调，读实际行数不抄常量；行高默认 24、
         * 表头高同理，读实际值）。 */
        rows = XTableWidget_rowCount(tabs[i]);
        h = (int)tabs[i]->m_headerHeight +
            XTableView_rowHeight(&tabs[i]->m_base, 0) * rows;
        XWidget_setFixedWidth((XWidget*)tabs[i], w);
        XWidget_setFixedHeight((XWidget*)tabs[i], h);
    }
    /* setFixed 不失效布局（activate 会幂等早退），必须显式 invalidate。 */
    XLayout_invalidate((XLayout*)&s_mbSlave.layData);
    XLayout_activate((XLayout*)&s_mbSlave.layData);
    /* 显式落几何：保留 activate 摆出的 x/y，只回写定尺宽高（实测本框
     * 架 activate 有幂等早退路径，可能不把新定尺落到 widget 上）。 */
    for (i = 0; i < 2; ++i) {
        XTableWidget* tbl = tabs[i];
        int rows;
        if (!tbl) continue;
        rows = XTableWidget_rowCount(tbl);
        h = (int)tbl->m_headerHeight +
            XTableView_rowHeight(&tbl->m_base, 0) * rows;
        XWidget_setGeometry((XWidget*)tbl,
                            XWidget_x((XWidget*)tbl),
                            XWidget_y((XWidget*)tbl), w, h);
        mb_slaveApplyRegColWidths(tbl, w);
    }
}


/** @brief 视口解算（幂等；build 末尾 / 内容根 resize / adapt 三入口共用，
 *  重复无害）。
 *  [全宽纵向四段式 2026-10-18] 双档（宽档横排/紧凑档纵排）与翻转逻辑
 *  整体删除——数据区恒纵向单列铺满整宽，无档位可言。
 *  [10-18 二次追加] 灯格**可见列数** = 段宽/单元宽（随宽度自动增减），
 *  列数或点数变化才重建（换行铺排，宿主高随行数重算）；表几何每拍
 *  跟随段宽（满高全展开 + 列宽铺满）。无独立滚动壳，无逐拍壳宽跟随。 */
static void mb_slaveSyncViewport(void)
{
    static int s_printed = 0;
    int availW;
    int cols;
    int maxPts;
    int rawW;
    if (!s_mbSlave.dataArea) return;
    /* 先激活页根布局再读数据区几何（基类 resize 路径的激活在事件
     * 派发之后，此处读宽须先行——同主站 MbMasterRoot 写法）。 */
    if (XWidget_layout(s_mbSlave.pageRoot))
        XLayout_activate(XWidget_layout(s_mbSlave.pageRoot));
    rawW = XWidget_width((XWidget*)s_mbSlave.dataArea);
    availW = rawW;
    /* 只防 0/负与未定尺兜底，真实几何优先（同旧口径）。 */
    if (availW < MB_SLAVE_MIN_AVAIL_W) availW = MB_SLAVE_MIN_AVAIL_W;
    /* [竖屏适配 2026-10-25] 宽度分档（只在翻档那一拍动作）：紧凑档把
     * 通道行/启动行/DI·DO·IR·HR 标题行翻纵向单列——这些行横排总宽
     * 400~800px，竖屏 400 宽必被右缘裁掉且无横滚条（实测「DI全开/
     * 全关」「10进制」「本站地址」整组不可达），单列是唯一不裁的排法
     * （定式见文件头 mb_regParseText 后的共用说明）；寄存器表行高/
     * 表头同步换触控口径。置 gridCols=-1 强制下方幂等门控走一次灯格
     * 重建，让纵距切换生效。宽档恢复横排（桌面 1000x700 现状）。 */
    {
        int compact = (availW < MB_COMPACT_MAX_W) ? 1 : 0;
        if (compact != s_mbSlave.compact) {
            XBoxLayoutDirection dir = compact
                ? XBoxLayoutDirection_TopToBottom
                : XBoxLayoutDirection_LeftToRight;
            s_mbSlave.compact = compact;
            XBoxLayout_setDirection(&s_mbSlave.layChannel, dir);
            XBoxLayout_setDirection(&s_mbSlave.layStart, dir);
            XBoxLayout_setDirection(&s_mbSlave.layDiTitle, dir);
            XBoxLayout_setDirection(&s_mbSlave.layDoTitle, dir);
            XBoxLayout_setDirection(&s_mbSlave.layIrTitle, dir);
            XBoxLayout_setDirection(&s_mbSlave.layHrTitle, dir);
            mb_regTablesApplyTier(s_mbSlave.irTable, s_mbSlave.hrTable,
                                  compact);
            s_mbSlave.gridCols = -1;
        }
    }
    /* 可见列数 = 宽度 / 单元宽（至少 1 列；宽度收紧时换行加行）。 */
    cols = availW / MB_CELL_W;
    if (cols < 1) cols = 1;
    maxPts = (s_mbSlave.inCount > s_mbSlave.outCount) ? s_mbSlave.inCount
                                                      : s_mbSlave.outCount;
    /* [R11 实测校正 2026-10-18] 首见**成规模**视口时打一条实测口径。
     * 门槛 rawW>200：堆叠布局首拍给的是控件默认尺寸（autotest 实测
     * vp=100x30），那时尚未就位，打出来无校正价值。 */
    if (!s_printed && rawW > 200) {
        s_printed = 1;
        XPrintf("XGuiWindowDemo: mbSlave vp=%dx%d avail=%d"
                " cols=%d pts=%d\n",
                s_mbSlave.pageRoot ? XWidget_width(s_mbSlave.pageRoot) : 0,
                s_mbSlave.pageRoot ? XWidget_height(s_mbSlave.pageRoot) : 0,
                rawW, cols, maxPts);
    }
    /* 幂等门控：只有列数或点数真变了才重建灯格（避免每次 resize 全量
     * 重建；表几何由 applyRegGeometry 每拍跟随，不经重建）。 */
    if (cols != s_mbSlave.gridCols || maxPts != s_mbSlave.gridPts) {
        s_mbSlave.gridCols = cols;
        s_mbSlave.gridPts = maxPts;
        mb_slaveRebuildGrids();
        mb_slaveEchoAll();
    }
    mb_slaveApplyRegGeometry(availW);
    /* [滚动壳下沉 2026-10-29] 换行行数/表定尺变化都会改内容首选高——
     * 触发框架重排版收敛内容高与滚动范围（几何写回无变化即幂等早退，
     * 不会与 resize 入口成环；链内重入——本函数经内容 resizeEvent 被
     * 框架重排版触发时——由框架挡位挡住，外层两遍收敛负责终态；内容
     * 高是视口宽的纯函数，不振荡）。 */
    XScrollArea_updateWidgetGeometry(s_mbSlave.scroll);
}

/** @brief 通道连接参数重刷（每次启动都跑 ⇒ 改端口后立即生效）。
 *  [泄漏修 2026-10-18] setConnectionParameter_move 两分支皆**所有权转移**
 *  （XModbusDevice.c:139-152：槽非空走 XClassMove，空走 XVariant_create_
 *  move），而 XVariant 是堆对象（XVariant.c:53-59 Set_Class_IsHeap）⇒
 *  转移后必须显式删外壳，否则每点一次「启动」漏一个。不用 _ref：那支
 *  是「删旧值+直接存指针」的借用语义，调用方还得保活。 */
static void mb_slaveApplyChannelParams(void)
{
    XModbusServer* srv = s_mbSlave.server;
    int channel = s_mbSlave.channelCombo
                    ? XComboBox_currentIndex(s_mbSlave.channelCombo) : 0;
    XVariant* var = NULL;
    if (!srv) return;
    XModbusServer_setServerAddress(srv, XSpinBox_value(s_mbSlave.unitSpin));
#if XMODBUS_TCP_ON
    if (channel == 0) {
        int port = s_mbSlave.tcpPortEdit
                       ? atoi(XLineEdit_text(s_mbSlave.tcpPortEdit)) : 15020;
        if (port <= 0 || port > 65535) port = 15020;
        var = XVariant_create_int(port);
        if (var) {
            XModbusDevice_setConnectionParameter_move(
                (XModbusDevice*)srv,
                XModbusDevice_NetworkPortParameter, var);
            XClassDelete((XClass*)var);
            var = NULL;
        }
    }
#endif
#if XMODBUS_RTU_ON
    if (channel == 1) {
        const char* name = s_mbSlave.serialNameCombo
                ? XComboBox_currentText_2(s_mbSlave.serialNameCombo) : "";
        int baud = 9600;
        if (!name || !name[0]) name = MB_DEFAULT_SERIAL_NAME;
        baud = mb_parseBaudCombo(s_mbSlave.serialBaudCombo);
        if (baud <= 0) baud = 9600;
        var = XString_toVariant(XString_create_utf8(name));
        if (var) {
            XModbusDevice_setConnectionParameter_move(
                (XModbusDevice*)srv,
                XModbusDevice_SerialPortNameParameter, var);
            XClassDelete((XClass*)var);
            var = NULL;
        }
        var = XVariant_create_int(baud);
        if (var) {
            XModbusDevice_setConnectionParameter_move(
                (XModbusDevice*)srv,
                XModbusDevice_SerialBaudRateParameter, var);
            XClassDelete((XClass*)var);
            var = NULL;
        }
        /* 8N1：与主站同口径（主站侧同样显式写死这三个参数）。 */
        var = XVariant_create_int(XSerialPort_Data8);
        if (var) {
            XModbusDevice_setConnectionParameter_move(
                (XModbusDevice*)srv,
                XModbusDevice_SerialDataBitsParameter, var);
            XClassDelete((XClass*)var);
            var = NULL;
        }
        var = XVariant_create_int(XSerialPort_NoParity);
        if (var) {
            XModbusDevice_setConnectionParameter_move(
                (XModbusDevice*)srv,
                XModbusDevice_SerialParityParameter, var);
            XClassDelete((XClass*)var);
            var = NULL;
        }
        var = XVariant_create_int(XSerialPort_OneStop);
        if (var) {
            XModbusDevice_setConnectionParameter_move(
                (XModbusDevice*)srv,
                XModbusDevice_SerialStopBitsParameter, var);
            XClassDelete((XClass*)var);
            var = NULL;
        }
    }
#endif
    (void)var;
}

/** @brief 建常驻 server 对象（幂等）：建对象即挂 map/接信号/刷参数。
 *  [常驻 2026-10-18] 写路径不需连接态——setData2 → writeData 只判
 *  server/unit/map/键/地址，全程不看 device state ⇒ 建好未监听也能
 *  单机点灯改寄存器。 */
static void mb_slaveEnsureServer(void)
{
    int channel = s_mbSlave.channelCombo
                    ? XComboBox_currentIndex(s_mbSlave.channelCombo) : 0;
    XModbusServer* srv = NULL;
    if (s_mbSlave.server) return;
#if XMODBUS_TCP_ON
    if (channel == 0) {
        XModbusTcpServer* ts = XModbusTcpServer_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE);
        if (ts) srv = (XModbusServer*)ts;
    }
#endif
#if XMODBUS_RTU_ON
    if (channel == 1) {
        XModbusRtuSerialServer* rs = XModbusRtuSerialServer_create_ex(
            XCLASS_DEFAULT_MEMORY_TYPE);
        if (rs) srv = (XModbusServer*)rs;
    }
#endif
    if (!srv) return;
    s_mbSlave.server = srv;
    mb_slaveRebuildMap();
    XObject_connect((XObject*)srv,
                      (size_t)XModbusServer_dataWritten_signal(NULL, 0, 0, 0),
                      (XObject*)s_mbSlave.root, mb_slaveOnDataWritten,
                      XConnectionType_Direct);
    XObject_connect((XObject*)srv,
                      (size_t)XModbusServer_dataRead_signal(NULL, 0, 0, 0),
                      (XObject*)s_mbSlave.root, mb_slaveOnDataRead,
                      XConnectionType_Direct);
    mb_slaveApplyChannelParams();
}

/** @brief 从站点数/重建控件启动态门控（2026-10-24 用户需求）：监听中
 *  禁改 DI/DO/IR/HR 数量与「按点数重建」——服务会话中途改表形状会让
 *  主站轮询所见不一致；停止/启动失败解锁（停止期间可单机调）。 */
static void mb_slaveSetCountsEnabled(bool on)
{
    if (s_mbSlave.inCountSpin)
        XWidget_setEnabled((XWidget*)s_mbSlave.inCountSpin, on);
    if (s_mbSlave.outCountSpin)
        XWidget_setEnabled((XWidget*)s_mbSlave.outCountSpin, on);
    if (s_mbSlave.applyDiBtn)
        XWidget_setEnabled((XWidget*)s_mbSlave.applyDiBtn, on);
    if (s_mbSlave.applyDoBtn)
        XWidget_setEnabled((XWidget*)s_mbSlave.applyDoBtn, on);
    if (s_mbSlave.irCountSpin)
        XWidget_setEnabled((XWidget*)s_mbSlave.irCountSpin, on);
    if (s_mbSlave.hrCountSpin)
        XWidget_setEnabled((XWidget*)s_mbSlave.hrCountSpin, on);
    if (s_mbSlave.applyIrBtn)
        XWidget_setEnabled((XWidget*)s_mbSlave.applyIrBtn, on);
    if (s_mbSlave.applyHrBtn)
        XWidget_setEnabled((XWidget*)s_mbSlave.applyHrBtn, on);
}

/** @brief 从站启动/停止（server 常驻，停止只断连不销毁）。 */
static void mb_slaveStartStop(void)
{
    if (s_mbSlave.listening) {
        XModbusDevice_disconnectDevice((XModbusDevice*)s_mbSlave.server);
        s_mbSlave.listening = false;
        if (s_mbSlave.stateLabel)
            XLabel_setText_2(s_mbSlave.stateLabel,
                             "\xE5\xB7\xB2\xE5\x81\x9C\xE6\xAD\xA2"); /* 已停止 */
        if (s_mbSlave.startBtn)
            XPushButton_setText_2(s_mbSlave.startBtn,
                                  "\xE5\x90\xAF\xE5\x8A\xA8");  /* 启动 */
        mb_slaveSetCountsEnabled(true);
        return;
    }
    s_mbSlave.inCount = s_mbSlave.inCountSpin
                            ? XSpinBox_value(s_mbSlave.inCountSpin) : 8;
    s_mbSlave.outCount = s_mbSlave.outCountSpin
                             ? XSpinBox_value(s_mbSlave.outCountSpin) : 8;
    if (s_mbSlave.inCount > MB_SLAVE_MAX_POINTS)
        s_mbSlave.inCount = MB_SLAVE_MAX_POINTS;
    if (s_mbSlave.outCount > MB_SLAVE_MAX_POINTS)
        s_mbSlave.outCount = MB_SLAVE_MAX_POINTS;
    mb_slaveSyncViewport();
    if (s_mbSlave.server) mb_slaveRebuildMap();
    mb_slaveEnsureServer();
    if (!s_mbSlave.server) return;
    /* 每次启动重刷参数：修「改端口/波特率后不生效」。 */
    mb_slaveApplyChannelParams();
    if (XModbusDevice_connectDevice((XModbusDevice*)s_mbSlave.server)) {
        s_mbSlave.listening = true;
        if (s_mbSlave.stateLabel)
            XLabel_setText_2(s_mbSlave.stateLabel,
                             "\xE7\x9B\x91\xE5\x90\xAC\xE4\xB8\xAD");
                             /* 监听中 */
        if (s_mbSlave.startBtn)
            XPushButton_setText_2(s_mbSlave.startBtn,
                                  "\xE5\x81\x9C\xE6\xAD\xA2");  /* 停止 */
        mb_slaveEchoAll();
        mb_slaveSetCountsEnabled(false);
    } else {
        /* [R12 行为变更 2026-10-18] 不再 deleteLater：失败保留对象，
         * 用户改端口可直接重试；停止期间数据区仍在（可继续单机调）。 */
        s_mbSlave.listening = false;
        if (s_mbSlave.stateLabel)
            XLabel_setText_2(s_mbSlave.stateLabel,
                             "\xE5\x90\xAF\xE5\x8A\xA8\xE5\xA4\xB1\xE8\xB4\xA5");
                             /* 启动失败 */
        if (s_mbSlave.startBtn)
            XPushButton_setText_2(s_mbSlave.startBtn,
                                  "\xE5\x90\xAF\xE5\x8A\xA8");  /* 启动 */
        /* [诊断 2026-10-28] 失败原因只落在标签上，串口打不开时无从下手；
         * 这里把通道/端口/波特率/框架错误串打到日志。 */
        {
            int channel = s_mbSlave.channelCombo
                            ? XComboBox_currentIndex(s_mbSlave.channelCombo) : 0;
            const char* port = "";
            int baud = 0;
            XString* err = XModbusDevice_errorString((XModbusDevice*)s_mbSlave.server);
            if (channel == 1 && s_mbSlave.serialNameCombo)
                port = XComboBox_currentText_2(s_mbSlave.serialNameCombo);
            if (channel == 1 && s_mbSlave.serialBaudCombo)
                baud = mb_parseBaudCombo(s_mbSlave.serialBaudCombo);
            XPrintf("XGuiWindowDemo: mbSlave start FAILED ch=%d port=%s baud=%d err=%s\n",
                    channel, port ? port : "", baud,
                    err ? XString_toUtf8(err) : "");
            if (err) XClassDelete((XClass*)err);
        }
    }
}

/** @brief 从站启动按钮槽。 */
static void mb_slaveStartSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    mb_slaveStartStop();
}

/** @brief 从站通道切换槽：参数行（含标签）可见性 + 重建引擎对象。 */
static void mb_slaveOnChannelChanged(XObject* sender, XVarList* args)
{
    int idx;
    (void)sender; (void)args;
    if (!s_mbSlave.channelCombo) return;
    idx = XComboBox_currentIndex(s_mbSlave.channelCombo);
    if (s_mbSlave.tcpLbl)
        XWidget_setVisible((XWidget*)s_mbSlave.tcpLbl, idx == 0);
    if (s_mbSlave.tcpPortEdit)
        XWidget_setVisible((XWidget*)s_mbSlave.tcpPortEdit, idx == 0);
    if (s_mbSlave.serialLbl)
        XWidget_setVisible((XWidget*)s_mbSlave.serialLbl, idx == 1);
    if (s_mbSlave.serialNameCombo)
        XWidget_setVisible((XWidget*)s_mbSlave.serialNameCombo, idx == 1);
    if (s_mbSlave.serialBaudCombo)
        XWidget_setVisible((XWidget*)s_mbSlave.serialBaudCombo, idx == 1);
    if (s_mbSlave.server) {
        /* 监听中不允许换通道（引擎类型已定型，否则要重连）。 */
        if (s_mbSlave.listening) return;
        /* [C16/R13 2026-10-18] 框架侧「发送方析构是否摘除接收方连接」
         * **未验证**（XObject.c:131-135 只释放自身 m_signalSlot；:89-125
         * 是事件过滤器表，不是信号反向索引）⇒ 不依赖框架语义，显式
         * 断开后再 deleteLater。 */
        XObject_disconnect((XObject*)s_mbSlave.server,
                             (size_t)XModbusServer_dataWritten_signal(
                                 NULL, 0, 0, 0),
                             (XObject*)s_mbSlave.root,
                             mb_slaveOnDataWritten);
        XObject_disconnect((XObject*)s_mbSlave.server,
                             (size_t)XModbusServer_dataRead_signal(
                                 NULL, 0, 0, 0),
                             (XObject*)s_mbSlave.root,
                             mb_slaveOnDataRead);
        XObject_deleteLater((XObject*)s_mbSlave.server);
        s_mbSlave.server = NULL;
        mb_slaveDropUnits();   /* map 随 server 释放，缓存指针必须清。 */
    }
    mb_slaveEnsureServer();
    mb_slaveSyncViewport();
}

/** @brief 「按点数重建」公共实现（点数 SpinBox 调整后应用）。
 *  [10-18 用户追加规格⑤] 单按钮拆成 DI/DO 两枚后，本实现被两个分立槽
 *  共用：重建天然按两个 SpinBox 全量解算——mb_slaveRebuildMap 保值语义
 *  （不重建 map）原样保留。[16点读回根修 2026-10-19] DI/DO 位单元已满
 *  容量建足，本路径不再 resize 位单元（根因见 rebuildMap 注释），点数
 *  只影响灯格行数与回显范围。 */
static void mb_slaveApplyCounts(void)
{
    s_mbSlave.inCount = s_mbSlave.inCountSpin
                            ? XSpinBox_value(s_mbSlave.inCountSpin) : 8;
    s_mbSlave.outCount = s_mbSlave.outCountSpin
                             ? XSpinBox_value(s_mbSlave.outCountSpin) : 8;
    if (s_mbSlave.inCount > MB_SLAVE_MAX_POINTS)
        s_mbSlave.inCount = MB_SLAVE_MAX_POINTS;
    if (s_mbSlave.outCount > MB_SLAVE_MAX_POINTS)
        s_mbSlave.outCount = MB_SLAVE_MAX_POINTS;
    if (s_mbSlave.server) mb_slaveRebuildMap();
    /* 点数变 → 行数可能变 → 灯格重建（幂等门控在 syncViewport 内）。 */
    mb_slaveSyncViewport();
    mb_slaveEchoAll();
}

/** @brief 段①「按点数重建(输入)」槽：与段②槽互不相似（sender 不可信
 *  契约——方向/身份写死在槽身份里，不靠 sender 判别）。 */
static void mb_slaveApplyDiSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    mb_slaveApplyCounts();
}

/** @brief 段②「按点数重建(输出)」槽。 */
static void mb_slaveApplyDoSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    mb_slaveApplyCounts();
}

/** @brief IR/HR 数量 SpinBox 变更（[10-18 三次追加]）：1..256，变更走
 *  setValueCount 保值语义（mb_slaveRebuildMap 已把四单元全量并入保值
 *  分支）+ 表 setRowCount 同步 + 新行补文本行，已填值不丢。
 *  @details [10-19 框架编辑器迁移] 行观察态皆纯文本，扩缩容只剩行数
 *           同步：扩容新行 mb_slaveMountRegRow 写地址+初值，随后
 *           echoAll 从 map 回显（收缩前写进 map 的值随扩容回来——
 *           「已填值不丢」的闭环）；收缩由框架 setRowCount 缩表，无
 *           挂件指针要清。
 *           槽分立两枚（sender 不可信契约，同 applyDi/applyDo 口径）。 */
static void mb_slaveApplyRegCounts(void)
{
    int newIr = s_mbSlave.irCountSpin
                    ? XSpinBox_value(s_mbSlave.irCountSpin) : MB_SLAVE_REG_ROWS;
    int newHr = s_mbSlave.hrCountSpin
                    ? XSpinBox_value(s_mbSlave.hrCountSpin) : MB_SLAVE_REG_ROWS;
    XTableWidget* tabs[2];
    int counts[2];
    int t;
    if (newIr < 0) newIr = 0;   /* [2026-10-28 数量可归零] 0 行=不模拟该区。 */
    if (newIr > MB_SLAVE_REG_MAX_ROWS) newIr = MB_SLAVE_REG_MAX_ROWS;
    if (newHr < 0) newHr = 0;
    if (newHr > MB_SLAVE_REG_MAX_ROWS) newHr = MB_SLAVE_REG_MAX_ROWS;
    tabs[0] = s_mbSlave.irTable;   tabs[1] = s_mbSlave.hrTable;
    counts[0] = newIr;             counts[1] = newHr;
    /* 先改 map 容量（保值）再动表：新行回显时值已可读。 */
    if (s_mbSlave.server) mb_slaveRebuildMap();
    for (t = 0; t < 2; ++t) {
        XTableWidget* tbl = tabs[t];
        int oldRows;
        int i;
        int hex = (t == 0) ? s_mbSlave.irHex : s_mbSlave.hrHex;
        if (!tbl) continue;
        oldRows = XTableWidget_rowCount(tbl);
        XTableWidget_setRowCount(tbl, counts[t]);
        if (counts[t] > oldRows) {
            for (i = oldRows; i < counts[t]; ++i)
                mb_slaveMountRegRow(tbl, i, hex);
        }
    }
    s_mbSlave.irCount = newIr;
    s_mbSlave.hrCount = newHr;
    mb_slaveEchoAll();       /* 新行从 map 回显；旧行刷新保值结果。 */
    /* 行数变化 ⇒ 表满高定尺与整页内容高都要重收敛（applyRegGeometry 读
     * 实际行数；syncViewport 幂等，重复无害）。 */
    mb_slaveSyncViewport();
}

/** @brief IR 数量 SpinBox 槽。 */
static void mb_slaveIrCountSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    mb_slaveApplyRegCounts();
}

/** @brief HR 数量 SpinBox 槽。 */
static void mb_slaveHrCountSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    mb_slaveApplyRegCounts();
}

#if !defined(_WIN32) && XMODBUS_TCP_ON
/* [死链巡检下沉 2026-10-29] 应用层死链巡检机制（mb_slaveDeadClientPred
 * 假 EOF 复核探测 + mb_slaveSweepDeadClientsCb 1s 定时器 + 页内
 * reapTimer）整族收编框架：XModbusTcpServer 内置 1s 巡检定时器（open
 * 启动/close 停止）与 XModbusTcpServer_sweepDeadClients 公开 API，探测
 * 手法与回收动作逐条同源（见 XModbusTcpServer.c 死链巡检段注）。 */
#endif /* !_WIN32 && XMODBUS_TCP_ON */

/* ================================================================
 * 页面构建
 * ================================================================ */

/* ==================== 页根控件（表随视口重解算） ====================
 * [布局容器化 2026-10-17] adapt 置空后，寄存器表「列组随视口宽/显示
 * 行随视口高」的持续保持改由页根 resize 承接：先显式激活页根布局器
 * （基类 resize 路径的布局激活在事件派发之后，此处读表宽须先行），
 * 再按原 adapt 口径重解算表格内部——仅列宽/行数，不涉子件坐标。 */
static void mb_masterRegSyncViewport(void)
{
    /* [2026-10-24 两表布局] 表几何每拍跟随（内容根 resize/扩容槽/构建
     * 末三入口）：宽=内容根宽（fit 链已设为视口宽），高=表头+行数×行高
     * （满高全展开，超页由整页竖滚承担），列宽 地址:值=45:55 铺满表宽
     * ——与从站 mb_slaveApplyRegGeometry 同套路。本框架实测
     * XTableWidget 在盒式布局条目不贡献可分配宽，必须显式定尺（旧单
     * 表的「撑满」是列组 sizeHint 恰近页宽的假象，两表 2 列 hint 只有
     * ~220px 就原形毕露）。 */
    XTableWidget* tabs[2];
    int w;
    int i;
    tabs[0] = s_mb.irTable;
    tabs[1] = s_mb.hrTable;
    if (!tabs[0] && !tabs[1]) return;
    w = s_mb.root ? XWidget_width(s_mb.root) : 0;
    /* [竖屏适配 2026-10-25] 扣除页根左右边距（build 定的 12+12）：表宽
     * =整宽时右缘越出边距被视口裁掉（右框线消失、表头文字贴死裁切
     * 边），也给整页竖滚条留出留白。 */
    w -= 24;
    if (w < 260) w = 260; /* fit 首拍前宽度未定，最小可读宽兜底。 */
    /* 宽度分档先行：翻档会改表行高，必须赶在下面按行高算表满高之前
     * （见 mb_masterApplyTier；未翻档时本调用零动作）。 */
    mb_masterApplyTier(w);
    for (i = 0; i < 2; ++i) {
        XTableWidget* tbl = tabs[i];
        int rows;
        int h;
        if (!tbl) continue;
        rows = XTableWidget_rowCount(tbl);
        h = (int)tbl->m_headerHeight +
            XTableView_rowHeight(&tbl->m_base, 0) * rows;
        XWidget_setFixedWidth((XWidget*)tbl, w);
        XWidget_setFixedHeight((XWidget*)tbl, h);
    }
    XLayout_invalidate((XLayout*)&s_mb.layRoot);
    XLayout_activate((XLayout*)&s_mb.layRoot);
    /* 显式落几何：保留 activate 摆出的 x/y，只回写定尺宽高（从站同款
     * 双保险，实测 activate 有幂等早退路径）。 */
    for (i = 0; i < 2; ++i) {
        XTableWidget* tbl = tabs[i];
        int rows;
        int h;
        if (!tbl) continue;
        rows = XTableWidget_rowCount(tbl);
        h = (int)tbl->m_headerHeight +
            XTableView_rowHeight(&tbl->m_base, 0) * rows;
        XWidget_setGeometry((XWidget*)tbl, XWidget_x((XWidget*)tbl),
                            XWidget_y((XWidget*)tbl), w, h);
        mb_slaveApplyRegColWidths(tbl, w);
    }
    /* [滚动壳下沉 2026-10-29] 表定尺/扩容改内容首选高：触发框架重排版
     * 收敛内容高与滚动范围（链内重入由框架挡位挡住，外层两遍收敛）。 */
    XScrollArea_updateWidgetGeometry(s_mb.scroll);
}

/** @brief 主站灯格按当前档位重摆（仅在档位翻转那一拍被 applyTier 调用）
 *  ：纵距 22↔44 换触控口径，网格宿主高随行数×纵距重算（宽档回 build
 *  时的 84 口径，桌面现状不变）。 */
static void mb_masterRepositionGrids(void)
{
    int pitch = mb_cellPitchH(s_mb.compact);
    int i;
    for (i = 0; i < MB_SLAVE_MAX_POINTS; ++i) {
        if (s_mb.inCells[i])
            XWidget_setGeometry((XWidget*)s_mb.inCells[i],
                                MB_GRID_X0 + (i % MB_GRID_COLS) * MB_CELL_W,
                                (i / MB_GRID_COLS) * pitch,
                                MB_CELL_W - 4, pitch - 4);
        if (s_mb.outCells[i])
            XWidget_setGeometry((XWidget*)s_mb.outCells[i],
                                MB_GRID_X0 + (i % MB_GRID_COLS) * MB_CELL_W,
                                (i / MB_GRID_COLS) * pitch,
                                MB_CELL_W - 4, pitch - 4);
    }
    if (s_mb.inGridHost) {
        int rows = (s_mb.inCount + MB_GRID_COLS - 1) / MB_GRID_COLS;
        if (rows < 1) rows = 1;
        /* 高=行数×纵距（两档同式）：旧宽档写死 84（≈3.8 行）⇒ 点数 >15 时
         * 第 4 行起被宿主裁掉（2026-11-16 现场「数量过多会截断」）。宿主高
         * 是布局条目的首选高，必须随重建后的实际行数落，并同步 sizeHint
         * （裸 XWidget 的 sizeHint 初值 (-1,-1) 会被度量回退成 0）。 */
        XWidget_setFixedHeight(s_mb.inGridHost, rows * pitch);
        {
            XSize hint;
            XSize_init(&hint, MB_GRID_X0 + MB_GRID_COLS * MB_CELL_W,
                       rows * pitch);
            XWidget_setSizeHint(s_mb.inGridHost, &hint);
        }
    }
    if (s_mb.outGridHost) {
        int rows = (s_mb.outCount + MB_GRID_COLS - 1) / MB_GRID_COLS;
        if (rows < 1) rows = 1;
        XWidget_setFixedHeight(s_mb.outGridHost, rows * pitch);
        {
            XSize hint;
            XSize_init(&hint, MB_GRID_X0 + MB_GRID_COLS * MB_CELL_W,
                       rows * pitch);
            XWidget_setSizeHint(s_mb.outGridHost, &hint);
        }
    }
    /* 宿主高变化即布局条目首选高变化：显式失效并就地收敛（调用方可能是
     * 「按点数重建」按钮槽，不经档位切换路径）。 */
    XLayout_invalidate((XLayout*)&s_mb.layRoot);
    XLayout_activate((XLayout*)&s_mb.layRoot);
}

/** @brief 主站宽度分档（幂等；regSync/adapt 每拍调用，未翻档零动作）：
 *  可用宽 <MB_COMPACT_MAX_W 判紧凑档——
 *  - 参数合并行/双列点位/IR·HR 标题行翻纵向单列：这些行横排总宽
 *    500~800px，竖屏 400 宽下「服务器/端口/从站地址/单事务模式」
 *    「按点数重建/16进制」整组被推出视口且无横滚条（实测截图口径），
 *    翻单列是唯一不裁的排法；setDirection 为框架公开语义，空白条目
 *    自动横纵互换；
 *  - 寄存器表行高/表头、灯格纵距换触控口径。
 *  宽档全部恢复 build 装配时的横排/24 行高/全称表头/22 纵距（桌面
 *  1000x700 现状零改动）。 */
static void mb_masterApplyTier(int availW)
{
    int compact = (availW < MB_COMPACT_MAX_W) ? 1 : 0;
    if (compact == s_mb.compact) return;
    s_mb.compact = compact;
    {
        XBoxLayoutDirection dir = compact
            ? XBoxLayoutDirection_TopToBottom
            : XBoxLayoutDirection_LeftToRight;
        XBoxLayout_setDirection(&s_mb.layParams, dir);
        XBoxLayout_setDirection(&s_mb.layGrid, dir);
        XBoxLayout_setDirection(&s_mb.layIrTitle, dir);
        XBoxLayout_setDirection(&s_mb.layHrTitle, dir);
    }
    mb_regTablesApplyTier(s_mb.irTable, s_mb.hrTable, compact);
    mb_masterRepositionGrids();
    /* 翻档作废全部行度量：显式失效并就地 activate 一遍，adapt 直入
     * 本函数时也能自洽收敛（regSync 调用方随后还会再收敛一遍，幂等）。 */
    XLayout_invalidate((XLayout*)&s_mb.layRoot);
    XLayout_activate((XLayout*)&s_mb.layRoot);
}

XCLASS_DEFINE_BEGING(MbMasterRoot)
XCLASS_DEFINE_EXTEND_END(MbMasterRoot, XWidget)

/** @brief 主站页宿主：堆叠条目（页根）。resize 后铺满整页竖滚区
 *  scroll（滚动壳自身 resize 再驱动内容宽高收敛）。[10-19 对齐从站]
 *  旧口径「页根直铺+表格 stretch 钳入余高」作废：显示不全由页级竖滚
 *  条承担（屏 1024x600 显示不全的主诉）。 */
typedef struct MbMasterRoot
{
    XWidget m_base;      /**< XWidget 基类；必须是第一个成员。 */
} MbMasterRoot;

static void VMbMasterRoot_resizeEvent(XWidget* self, XEvent* event)
{
    XWidget* scroll;
    (void)event;
    if (!self) return;
    scroll = s_mb.scroll ? (XWidget*)s_mb.scroll : NULL;
    if (scroll) {
        XWidget_setGeometry(scroll, 0, 0, XWidget_width(self),
                            XWidget_height(self));
    }
}

XVtable* MbMasterRoot_class_init(void)
{
    XVTABLE_INIT_DEFAULT(MbMasterRoot)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent, VMbMasterRoot_resizeEvent);
    return XVTABLE_DEFAULT;
}

/** @brief 构建主站页宿主（堆叠条目；scroll 在 build 内挂其下）。 */
static XWidget* mb_masterCreateRoot(XWidget* parent)
{
    MbMasterRoot* root = (MbMasterRoot*)XMalloc_System(sizeof(MbMasterRoot));
    if (!root) return (XWidget*)0;
    XMemset(root, 0, sizeof(*root));
    XWidget_init(&root->m_base, parent, 0);
    XClassSetVtable(root, MbMasterRoot);
    return &root->m_base;
}

/** @brief 主站内容根：框架重排版（widgetResizable 几何写回）触发内容
 *  resize 后，激活页根布局并重解算表几何（原 MbSlaveScroll onFit 回调
 *  的等价锚点——在框架几何写回链内运行，重入由框架挡位收敛）。
 *  [滚动壳下沉 2026-10-29] 与从站 MbSlaveRoot 同构。 */
XCLASS_DEFINE_BEGING(MbMasterContent)
XCLASS_DEFINE_EXTEND_END(MbMasterContent, XWidget)

typedef struct MbMasterContent
{
    XWidget m_base;      /**< XWidget 基类；必须是第一个成员。 */
} MbMasterContent;

static void VMbMasterContent_resizeEvent(XWidget* self, XEvent* event)
{
    (void)event;
    if (!self) return;
    if (XWidget_layout(self))
        XLayout_activate(XWidget_layout(self));
    mb_masterRegSyncViewport();
}

XVtable* MbMasterContent_class_init(void)
{
    XVTABLE_INIT_DEFAULT(MbMasterContent)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent,
                             VMbMasterContent_resizeEvent);
    return XVTABLE_DEFAULT;
}

/** @brief 构建主站内容根（带 resize 重解算钩子的 XWidget 子类实例）。 */
static XWidget* mb_masterCreateContent(XWidget* parent)
{
    MbMasterContent* root =
        (MbMasterContent*)XMalloc_System(sizeof(MbMasterContent));
    if (!root) return (XWidget*)0;
    XMemset(root, 0, sizeof(*root));
    XWidget_init(&root->m_base, parent, 0);
    XClassSetVtable(root, MbMasterContent);
    return &root->m_base;
}

/** @brief [布局容器化 2026-10-17] 行/列布局装配定式：初始化并按序挂入
 *  父布局器（间距 4 对齐原 22/24 行高节奏；挂入次序=装配次序）。 */
static void mb_rowInit(XBoxLayout* row, XBoxLayout* parent,
                       XBoxLayoutDirection dir)
{
    XBoxLayout_init(row, dir);
    XLayout_setSpacing((XLayout*)row, 4);
    XBoxLayout_addLayout(parent, (XLayout*)row);
}

/** @brief [布局容器化 2026-10-17] 水平行左对齐收口：本框架布局器把
 *  行内多余空间均匀摊进行距（含链首/链尾），末尾补 stretch 条目把
 *  余量吃满——控件贴左成组，观感同改造前手写坐标。 */
static void mb_rowPack(XBoxLayout* row)
{
    XBoxLayout_addStretch(row, 1);
}

XWidget* demo_page_modbus_master_build(XWidget* parent,
                                       DemoPageStatusFn statusFn, void* user)
{
    XLabel* title = NULL;

    XMemset(&s_mb, 0, sizeof(s_mb));
    /* [连接反馈 2026-10-27] 接住主窗状态栏回调（此前弃用丢弃）：
     * 连接过程/断线/失败的 episode 级提醒经它进底部状态条。 */
    s_mb.statusFn = statusFn;
    s_mb.statusUser = user;
    s_mb.inCount = 8;
    s_mb.outCount = 8;

    if (!parent) return (XWidget*)0;
    {
        /* [10-19 对齐从站] 堆叠条目 = 页宿主（MbMasterRoot,普通 XWidget
         * 条目——堆叠对 XScrollArea 条目的几何分配异常(实测只给
         * 184x150 且不再重摆),故滚动壳**内嵌页宿主内部**绕开）;页宿主
         * resize 铺满 scroll,框架 widgetResizable 重排版驱动内容根
         * (pageRoot)宽高。[滚动壳下沉 2026-10-29] 内容根带 resize 钩子
         * （MbMasterContent）：框架几何写回触发的内容 resize 内重解算
         * 表几何（原 onFit 回调等价锚点）。 */
        XWidget* pageHost = mb_masterCreateRoot(parent);
        XWidget* scrollRoot;
        XWidget* pageRoot;
        if (!pageHost) return (XWidget*)0;
        scrollRoot = mb_slaveCreateScroll(pageHost);
        if (!scrollRoot) {
            XObject_deleteLater(pageHost);
            return (XWidget*)0;
        }
        pageRoot = mb_masterCreateContent(scrollRoot); /* 内容根。 */
        if (!pageRoot) {
            XObject_deleteLater(scrollRoot);
            XObject_deleteLater(pageHost);
            return (XWidget*)0;
        }
        s_mb.pageHost = pageHost;
        s_mb.scroll = (XScrollArea*)scrollRoot;
        s_mb.pageRoot = pageRoot;
        s_mb.root = pageRoot;
    }

    /* 页根纵向主布局：边距近似原装配 12/8；寄存器表 stretch 铺满余高
     * （原 adapt「表随视口拉满」的布局化承接）。 */
    XBoxLayout_init(&s_mb.layRoot, XBoxLayoutDirection_TopToBottom);
    XLayout_setContentsMargins((XLayout*)&s_mb.layRoot, 12, 8, 12, 8);
    XLayout_setSpacing((XLayout*)&s_mb.layRoot, 4);

    /* 标题行。 */
    mb_buildLabel(s_mb.root,
                  "Modbus \xE4\xB8\xBB\xE7\xAB\x99\xE8\xB0\x83\xE8\xAF\x95",
                  300, &title); /* Modbus 主站调试 */
    if (title) {
        XLabel_setTextPixelSize(title, 16);
        XBoxLayout_addWidget(&s_mb.layRoot, (XWidget*)title);
    }

    /* 连接参数合并行（[10-20 用户追加规格] 原通道/服务器/串口/从站地址
     * 四行并一行——右边太空。随通道显隐的条目在隐藏时主轴取 0 宽
     * （XLayoutItem isEmpty），行内自折叠不占位，TCP/串口互斥显示）。 */
    mb_rowInit(&s_mb.layParams, &s_mb.layRoot,
               XBoxLayoutDirection_LeftToRight);
    {
        XLabel* lbl = NULL;
        mb_buildLabel(s_mb.root, "\xE9\x80\x9A\xE9\x81\x93", 56, &lbl);
                        /* 通道 */
        if (lbl) XBoxLayout_addWidget(&s_mb.layParams, (XWidget*)lbl);
    }
    s_mb.channelCombo = mb_buildChannelCombo(s_mb.root, 140);
    if (s_mb.channelCombo)
        XBoxLayout_addWidget(&s_mb.layParams, (XWidget*)s_mb.channelCombo);
    XBoxLayout_addSpacing(&s_mb.layParams, 12);
    XObject_connect_2((XObject*)s_mb.channelCombo,
                      XSignal(XComboBox_activated_signal),
                      mb_masterChannelSlot);

    /* TCP 参数组（随通道显隐）。 */
    mb_buildLabel(s_mb.root, "\xE6\x9C\x8D\xE5\x8A\xA1\xE5\x99\xA8",
                  56, &s_mb.tcpLbl); /* 服务器 */
    if (s_mb.tcpLbl)
        XBoxLayout_addWidget(&s_mb.layParams, (XWidget*)s_mb.tcpLbl);
    s_mb.tcpAddrEdit = XLineEdit_create(s_mb.root, 0);
    if (s_mb.tcpAddrEdit) {
        /* [联调] env XGUI_DEMO_MB_HOST 预置服务器地址（真机远程 IO 直连）。 */
        {
            char hostEnv[64];
            mb_envCopy(hostEnv, sizeof(hostEnv), "XGUI_DEMO_MB_HOST");
            XLineEdit_setText(s_mb.tcpAddrEdit,
                              hostEnv[0] ? hostEnv : "127.0.0.1");
        }
        XWidget_setFixedWidth((XWidget*)s_mb.tcpAddrEdit, 120);
        XWidget_setFixedHeight((XWidget*)s_mb.tcpAddrEdit, 24);
        XWidget_show((XWidget*)s_mb.tcpAddrEdit);
        XBoxLayout_addWidget(&s_mb.layParams, (XWidget*)s_mb.tcpAddrEdit);
    }
    s_mb.tcpPortEdit = XLineEdit_create(s_mb.root, 0);
    if (s_mb.tcpPortEdit) {
        /* [联调] env XGUI_DEMO_MB_PORT 预置端口。 */
        {
            char portEnv[32];
            mb_envCopy(portEnv, sizeof(portEnv), "XGUI_DEMO_MB_PORT");
            XLineEdit_setText(s_mb.tcpPortEdit,
                              portEnv[0] ? portEnv : "15020");
        }
        XWidget_setFixedWidth((XWidget*)s_mb.tcpPortEdit, 62);
        XWidget_setFixedHeight((XWidget*)s_mb.tcpPortEdit, 24);
        XWidget_show((XWidget*)s_mb.tcpPortEdit);
        XBoxLayout_addWidget(&s_mb.layParams, (XWidget*)s_mb.tcpPortEdit);
    }

    /* 串口参数组（随通道显隐，与 TCP 组互斥）。 */
    mb_buildLabel(s_mb.root, "\xE4\xB8\xB2\xE5\x8F\xA3", 44, &s_mb.serialLbl);
                    /* 串口 */
    if (s_mb.serialLbl) {
        XWidget_setVisible((XWidget*)s_mb.serialLbl, false);
        XBoxLayout_addWidget(&s_mb.layParams, (XWidget*)s_mb.serialLbl);
    }
    /* 串口名下拉：每次弹出前经 XSerialPortInfo 重枚举（见 MbSerialCombo）。 */
    s_mb.serialNameCombo = mb_buildSerialCombo(s_mb.root, 110);
    if (s_mb.serialNameCombo) {
        XWidget_setVisible((XWidget*)s_mb.serialNameCombo, false);
        XBoxLayout_addWidget(&s_mb.layParams,
                             (XWidget*)s_mb.serialNameCombo);
    }
    s_mb.serialBaudCombo = mb_buildBaudCombo(s_mb.root, 76);
    if (s_mb.serialBaudCombo) {
        XWidget_setVisible((XWidget*)s_mb.serialBaudCombo, false);
        XBoxLayout_addWidget(&s_mb.layParams,
                             (XWidget*)s_mb.serialBaudCombo);
    }
    XBoxLayout_addSpacing(&s_mb.layParams, 12);

    /* 从站地址（两通道共用）。 */
    {
        XLabel* lbl = NULL;
        mb_buildLabel(s_mb.root,
                      "\xE4\xBB\x8E\xE7\xAB\x99\xE5\x9C\xB0\xE5\x9D\x80",
                      80, &lbl); /* 从站地址 */
        if (lbl) XBoxLayout_addWidget(&s_mb.layParams, (XWidget*)lbl);
    }
    s_mb.unitSpin = mb_buildSpin(s_mb.root, 60, 1, 247, 1);
    if (s_mb.unitSpin)
        XBoxLayout_addWidget(&s_mb.layParams, (XWidget*)s_mb.unitSpin);
    /* [485 长稳联调] env XGUI_DEMO_MB_UNIT=<1..247>：预置从站地址。
     * 真机多站（如电动球阀 10/11）没法靠下拉缺省 1 联调，加此入口让
     * 无头/自动化运行直接对准目标站号。 */
    {
        char unitEnv[16];
        mb_envCopy(unitEnv, sizeof(unitEnv), "XGUI_DEMO_MB_UNIT");
        if (unitEnv[0] && s_mb.unitSpin) {
            int u = atoi(unitEnv);
            if (u >= 1 && u <= 247)
                XSpinBox_setValue(s_mb.unitSpin, u);
        }
    }

    /* [单事务模式 2026-10-15] TCP 通道专用多选框：勾选后写请求不与在途
     * 轮询读流水线并发——在途未完成时写排队（后写胜出），回读完成后
     * 补发。适配仅支持单事务处理的远程 IO 模块/从机。仅 TCP 模式显示
     * （RTU 串口本身即单事务半双工）。 */
    s_mb.singleTxCheck = XCheckBox_create(s_mb.root, 0);
    if (s_mb.singleTxCheck) {
        XAbstractButton_setText_2((XAbstractButton*)s_mb.singleTxCheck,
                                "\xE5\x8D\x95\xE4\xBA\x8B\xE5\x8A\xA1\xE6\xA8\xA1\xE5\xBC\x8F");
        /* 单事务模式 */
        XWidget_setFixedWidth((XWidget*)s_mb.singleTxCheck, 150);
        XWidget_setFixedHeight((XWidget*)s_mb.singleTxCheck, 24);
        XObject_connect((XObject*)s_mb.singleTxCheck,
                          (size_t)XAbstractButton_toggled_signal(
                              (XAbstractButton*)s_mb.singleTxCheck, false),
                          (XObject*)s_mb.root, mb_masterSingleTxSlot,
                          XConnectionType_Direct);
        XWidget_show((XWidget*)s_mb.singleTxCheck);
        XBoxLayout_addSpacing(&s_mb.layParams, 12);
        XBoxLayout_addWidget(&s_mb.layParams, (XWidget*)s_mb.singleTxCheck);
    }
    mb_rowPack(&s_mb.layParams);

    /* 远程 IO 模块适配：节标题独立成行。 */
    mb_buildLabel(s_mb.root,
                  "\xE8\xBF\x9C\xE7\xA8\x8B IO \xE6\xA8\xA1\xE5\x9D\x97",
                  130, &s_mb.ioLbl); /* 远程 IO 模块 */
    if (s_mb.ioLbl)
        XBoxLayout_addWidget(&s_mb.layRoot, (XWidget*)s_mb.ioLbl);

    /* 输入/输出点数行。 */
    mb_rowInit(&s_mb.layIo, &s_mb.layRoot, XBoxLayoutDirection_LeftToRight);
    mb_buildLabel(s_mb.root, "\xE8\xBE\x93\xE5\x85\xA5\xE7\x82\xB9",
                  60, &s_mb.inLbl); /* 输入点 */
    if (s_mb.inLbl)
        XBoxLayout_addWidget(&s_mb.layIo, (XWidget*)s_mb.inLbl);
    {
        char inEnv[32];
        mb_envCopy(inEnv, sizeof(inEnv), "XGUI_DEMO_MB_IN");
        s_mb.inCountSpin = mb_buildSpin(s_mb.root, 60, 0, 64,
                                        inEnv[0] ? atoi(inEnv) : 8);
    }
    if (s_mb.inCountSpin)
        XBoxLayout_addWidget(&s_mb.layIo, (XWidget*)s_mb.inCountSpin);
    XBoxLayout_addSpacing(&s_mb.layIo, 22);
    mb_buildLabel(s_mb.root, "\xE8\xBE\x93\xE5\x87\xBA\xE7\x82\xB9",
                  60, &s_mb.outLbl); /* 输出点 */
    if (s_mb.outLbl)
        XBoxLayout_addWidget(&s_mb.layIo, (XWidget*)s_mb.outLbl);
    {
        char outEnv[32];
        mb_envCopy(outEnv, sizeof(outEnv), "XGUI_DEMO_MB_OUT");
        s_mb.outCountSpin = mb_buildSpin(s_mb.root, 60, 0, 64,
                                         outEnv[0] ? atoi(outEnv) : 8);
    }
    if (s_mb.outCountSpin)
        XBoxLayout_addWidget(&s_mb.layIo, (XWidget*)s_mb.outCountSpin);
    mb_rowPack(&s_mb.layIo);

    /* 轮询+连接行。 */
    mb_rowInit(&s_mb.layPoll, &s_mb.layRoot, XBoxLayoutDirection_LeftToRight);
    mb_buildLabel(s_mb.root, "\xE8\xBD\xAE\xE8\xAF\xA2(ms)",
                  80, &s_mb.pollLbl); /* 轮询(ms) */
    if (s_mb.pollLbl)
        XBoxLayout_addWidget(&s_mb.layPoll, (XWidget*)s_mb.pollLbl);
    s_mb.pollSpin = mb_buildSpin(s_mb.root, 70, 10, 5000, 1000);
    if (s_mb.pollSpin)
        XBoxLayout_addWidget(&s_mb.layPoll, (XWidget*)s_mb.pollSpin);
    XObject_connect((XObject*)s_mb.pollSpin,
                      (size_t)XSpinBox_valueChanged_signal(
                          (XSpinBox*)NULL),
                      (XObject*)s_mb.root, mb_masterPollPeriodSlot,
                      XConnectionType_Direct);
    /* [联调] env XGUI_DEMO_MB_POLL 预置轮询周期 ms（10..5000）。 */
    {
        char pollEnv[32];
        mb_envCopy(pollEnv, sizeof(pollEnv), "XGUI_DEMO_MB_POLL");
        if (pollEnv[0]) {
            int pv = atoi(pollEnv);
            if (pv >= 10 && pv <= 5000)
                XSpinBox_setValue(s_mb.pollSpin, pv);
        }
    }
    /* [POLLTRACE] env XGUI_DEMO_MB_POLLTRACE=1 开启轮询链路追踪。 */
    {
        char trEnv[16];
        mb_envCopy(trEnv, sizeof(trEnv), "XGUI_DEMO_MB_POLLTRACE");
        mb_pollTraceOn = (trEnv[0] == '1');
    }
    XBoxLayout_addSpacing(&s_mb.layPoll, 40);
    s_mb.connectBtn = XPushButton_create(s_mb.root, 0);
    if (s_mb.connectBtn) {
        XPushButton_setText_2(s_mb.connectBtn,
                              "\xE8\xBF\x9E\xE6\x8E\xA5"); /* 连接 */
        XWidget_setFixedWidth((XWidget*)s_mb.connectBtn, 90);
        XWidget_setFixedHeight((XWidget*)s_mb.connectBtn, 28);
        XObject_connect_2((XObject*)s_mb.connectBtn,
                          XSignal(XAbstractButton_clicked_signal),
                          mb_masterConnectSlot);
        XWidget_show((XWidget*)s_mb.connectBtn);
        XBoxLayout_addWidget(&s_mb.layPoll, (XWidget*)s_mb.connectBtn);
    }
    mb_rowPack(&s_mb.layPoll);

    /* 状态/统计两行（定高 22 铺满行宽，文本左对齐=原 360 宽标签观感）。 */
    s_mb.stateLabel = XLabel_create(s_mb.root, 0);
    if (s_mb.stateLabel) {
        XLabel_setText_2(s_mb.stateLabel,
                         "\xE6\x9C\xAA\xE8\xBF\x9E\xE6\x8E\xA5"); /* 未连接 */
        XWidget_setFixedHeight((XWidget*)s_mb.stateLabel, 22);
        XWidget_show((XWidget*)s_mb.stateLabel);
        XBoxLayout_addWidget(&s_mb.layRoot, (XWidget*)s_mb.stateLabel);
    }
    s_mb.statLabel = XLabel_create(s_mb.root, 0);
    if (s_mb.statLabel) {
        XLabel_setText_2(s_mb.statLabel,
                         "\xE8\xAF\xB7\xE6\xB1\x82: 0  \xE9\x94\x99\xE8\xAF"
                         "\xAF: 0"); /* 请求: 0 错误: 0 */
        XWidget_setFixedHeight((XWidget*)s_mb.statLabel, 22);
        XWidget_show((XWidget*)s_mb.statLabel);
        XBoxLayout_addWidget(&s_mb.layRoot, (XWidget*)s_mb.statLabel);
    }

    /* 点位双列行：左=输入（只读指示），右=输出（点击翻转）；两列 360
     * 定宽对齐原装配（原 x=12/400 双列摆位的布局化近似），列距 28 同原。
     * 输出标题行内标题靠左、全开/全关经 addStretch 贴列右（原
     * x=564/636 摆位的布局化近似）。 */
    mb_rowInit(&s_mb.layGrid, &s_mb.layRoot, XBoxLayoutDirection_LeftToRight);
    XLayout_setSpacing((XLayout*)&s_mb.layGrid, 28);

    /* 输入点列（只读指示）。 */
    mb_buildLabel(s_mb.root,
                  "\xE8\xBE\x93\xE5\x85\xA5\xE7\x82\xB9\xE7\x8A\xB6\xE6\x80"
                  "\x81(\xE5\x8F\xAA\xE8\xAF\xBB)",
                  180, &s_mb.diTitleLbl); /* 输入点状态(只读) */
    mb_rowInit(&s_mb.layGridIn, &s_mb.layGrid,
               XBoxLayoutDirection_TopToBottom);
    if (s_mb.diTitleLbl)
        XBoxLayout_addWidget(&s_mb.layGridIn, (XWidget*)s_mb.diTitleLbl);
    s_mb.inGridHost = XWidget_create(s_mb.root, 0);
    if (s_mb.inGridHost) {
        /* 定宽 360/定高 84（3 行点位，原紧凑档口径；网格单元坐标仍由
         * mb_masterRebuildGrids 按点数布点——表格内部口径不变）。 */
        XWidget_setFixedWidth(s_mb.inGridHost, 360);
        XWidget_setFixedHeight(s_mb.inGridHost, 84);
        XWidget_show(s_mb.inGridHost);
        XBoxLayout_addWidget(&s_mb.layGridIn, s_mb.inGridHost);
    }

    /* 输出点列（点击翻转）。 */
    mb_rowInit(&s_mb.layGridOut, &s_mb.layGrid,
               XBoxLayoutDirection_TopToBottom);
    mb_buildLabel(s_mb.root,
                  "\xE8\xBE\x93\xE5\x87\xBA\xE7\x82\xB9(\xE7\x82\xB9"
                  "\xE5\x87\xBB\xE7\xBF\xBB\xE8\xBD\xAC)",
                  160, &s_mb.doTitleLbl); /* 输出点(点击翻转) */
    mb_rowInit(&s_mb.layGridOutTitle, &s_mb.layGridOut,
               XBoxLayoutDirection_LeftToRight);
    if (s_mb.doTitleLbl)
        XBoxLayout_addWidget(&s_mb.layGridOutTitle, (XWidget*)s_mb.doTitleLbl);
    XBoxLayout_addStretch(&s_mb.layGridOutTitle, 1);
    s_mb.allOnBtn = XPushButton_create(s_mb.root, 0);
    if (s_mb.allOnBtn) {
        XPushButton_setText_2(s_mb.allOnBtn,
                              "\xE5\x85\xA8\xE5\xBC\x80"); /* 全开 */
        XWidget_setFixedWidth((XWidget*)s_mb.allOnBtn, 64);
        XWidget_setFixedHeight((XWidget*)s_mb.allOnBtn, 24);
        XObject_connect_2((XObject*)s_mb.allOnBtn,
                          XSignal(XAbstractButton_clicked_signal),
                          mb_masterAllOnSlot);
        XWidget_show((XWidget*)s_mb.allOnBtn);
        XBoxLayout_addWidget(&s_mb.layGridOutTitle, (XWidget*)s_mb.allOnBtn);
    }
    s_mb.allOffBtn = XPushButton_create(s_mb.root, 0);
    if (s_mb.allOffBtn) {
        XPushButton_setText_2(s_mb.allOffBtn,
                              "\xE5\x85\xA8\xE5\x85\xB3"); /* 全关 */
        XWidget_setFixedWidth((XWidget*)s_mb.allOffBtn, 64);
        XWidget_setFixedHeight((XWidget*)s_mb.allOffBtn, 24);
        XObject_connect_2((XObject*)s_mb.allOffBtn,
                          XSignal(XAbstractButton_clicked_signal),
                          mb_masterAllOffSlot);
        XWidget_show((XWidget*)s_mb.allOffBtn);
        XBoxLayout_addWidget(&s_mb.layGridOutTitle, (XWidget*)s_mb.allOffBtn);
    }
    s_mb.outGridHost = XWidget_create(s_mb.root, 0);
    if (s_mb.outGridHost) {
        XWidget_setFixedWidth(s_mb.outGridHost, 360);
        XWidget_setFixedHeight(s_mb.outGridHost, 84);
        XWidget_show(s_mb.outGridHost);
        XBoxLayout_addWidget(&s_mb.layGridOut, s_mb.outGridHost);
    }
    mb_rowPack(&s_mb.layGrid);

    /* ---- 寄存器两表面板（2026-10-24 改从站同款 IR/HR 分表）----
     * 原「类型/起始/数量/读」单表+写行退役：两区常驻常刷（轮询四相
     * DI→DO→IR→HR），不存在选错监视档的问题；值格双击编辑=FC6 写
     * （原写行能力由表格编辑承接），地址=行号 0 基与从站口径一致。 */
    mb_rowInit(&s_mb.layIrTitle, &s_mb.layRoot,
               XBoxLayoutDirection_LeftToRight);
    mb_buildLabel(s_mb.root,
                  "\xE8\xBE\x93\xE5\x85\xA5\xE5\xAF\x84\xE5\xAD\x98\xE5"
                  "\x99\xA8 IR", 150,
                  &s_mb.irTitleLbl); /* 输入寄存器 IR */
    if (s_mb.irTitleLbl)
        XBoxLayout_addWidget(&s_mb.layIrTitle, (XWidget*)s_mb.irTitleLbl);
    /* 起始地址（2026-10-24 用户需求）：远端寄存器不总在 0 基，读/写/
       地址列全链=起始+行号；已连接时禁改（见连接态门控）。 */
    mb_buildLabel(s_mb.root,
                  "\xE8\xB5\xB7\xE5\xA7\x8B", 36,
                  &s_mb.irStartLbl); /* 起始 */
    if (s_mb.irStartLbl)
        XBoxLayout_addWidget(&s_mb.layIrTitle, (XWidget*)s_mb.irStartLbl);
    s_mb.irAddrSpin = mb_buildSpin(s_mb.root, 60, 0, 65535, 0);
    if (s_mb.irAddrSpin) {
        XBoxLayout_addWidget(&s_mb.layIrTitle, (XWidget*)s_mb.irAddrSpin);
        XObject_connect((XObject*)s_mb.irAddrSpin,
                          (size_t)XSpinBox_valueChanged_signal(
                              (XSpinBox*)NULL),
                          (XObject*)s_mb.root, mb_masterIrAddrSlot,
                          XConnectionType_Direct);
    }
    s_mb.irAddr = 0;
    /* [2026-10-28 数量可归零] min=0：对无 IR/HR 区的远程 IO（如 MT3A-
     * IO1632，RO=RW=0）允许配 0，轮询相位跳过即不再吃异常。 */
    s_mb.irCountSpin = mb_buildSpin(s_mb.root, 64, 0, 16, 16);
    if (s_mb.irCountSpin) {
        XBoxLayout_addWidget(&s_mb.layIrTitle, (XWidget*)s_mb.irCountSpin);
        XObject_connect((XObject*)s_mb.irCountSpin,
                          (size_t)XSpinBox_valueChanged_signal(
                              (XSpinBox*)NULL),
                          (XObject*)s_mb.root, mb_masterIrCountSlot,
                          XConnectionType_Direct);
    }
    s_mb.applyIrBtn = XPushButton_create(s_mb.root, 0);
    if (s_mb.applyIrBtn) {
        XPushButton_setText_2(s_mb.applyIrBtn,
                              "\xE6\x8C\x89\xE7\x82\xB9\xE6\x95\xB0\xE9\x87"
                              "\x8D\xE5\xBB\xBA"); /* 按点数重建 */
        XWidget_setFixedWidth((XWidget*)s_mb.applyIrBtn, 110);
        XWidget_setFixedHeight((XWidget*)s_mb.applyIrBtn, 26);
        XObject_connect_2((XObject*)s_mb.applyIrBtn,
                          XSignal(XAbstractButton_clicked_signal),
                          mb_masterIrCountSlot);
        XWidget_show((XWidget*)s_mb.applyIrBtn);
        XBoxLayout_addWidget(&s_mb.layIrTitle, (XWidget*)s_mb.applyIrBtn);
    }
    /* 值显示格式（2026-10-24）：16进制/10进制，切换重排现表。 */
    s_mb.irFmtCombo = XComboBox_create(s_mb.root, 0);
    if (s_mb.irFmtCombo) {
        XComboBox_addItem_2(s_mb.irFmtCombo,
                "16\xE8\xBF\x9B\xE5\x88\xB6"); /* 16进制 */
        XComboBox_addItem_2(s_mb.irFmtCombo,
                "10\xE8\xBF\x9B\xE5\x88\xB6"); /* 10进制 */
        XComboBox_setCurrentIndex(s_mb.irFmtCombo, 0);
        XWidget_setFixedWidth((XWidget*)s_mb.irFmtCombo, 76);
        XWidget_setFixedHeight((XWidget*)s_mb.irFmtCombo, 24);
        XObject_connect_2((XObject*)s_mb.irFmtCombo,
                          XSignal(XComboBox_activated_signal),
                          mb_masterIrFmtSlot);
        XWidget_show((XWidget*)s_mb.irFmtCombo);
        XBoxLayout_addWidget(&s_mb.layIrTitle, (XWidget*)s_mb.irFmtCombo);
    }
    s_mb.irHex = 1;
    mb_rowPack(&s_mb.layIrTitle);
    /* 只读：主站 IR 只能看（FC4 回读面），双击不进编辑。 */
    mb_slaveBuildRegTable(s_mb.root, &s_mb.irTable, 16, s_mb.root,
                          s_mb.irHex, mb_masterIrCellChanged, 0);
    if (s_mb.irTable)
        XBoxLayout_addWidget(&s_mb.layRoot, (XWidget*)s_mb.irTable);
    s_mb.irCount = 16;

    mb_rowInit(&s_mb.layHrTitle, &s_mb.layRoot,
               XBoxLayoutDirection_LeftToRight);
    mb_buildLabel(s_mb.root,
                  "\xE4\xBF\x9D\xE6\x8C\x81\xE5\xAF\x84\xE5\xAD\x98\xE5"
                  "\x99\xA8 HR", 150,
                  &s_mb.hrTitleLbl); /* 保持寄存器 HR */
    if (s_mb.hrTitleLbl)
        XBoxLayout_addWidget(&s_mb.layHrTitle, (XWidget*)s_mb.hrTitleLbl);
    mb_buildLabel(s_mb.root,
                  "\xE8\xB5\xB7\xE5\xA7\x8B", 36,
                  &s_mb.hrStartLbl); /* 起始 */
    if (s_mb.hrStartLbl)
        XBoxLayout_addWidget(&s_mb.layHrTitle, (XWidget*)s_mb.hrStartLbl);
    s_mb.hrAddrSpin = mb_buildSpin(s_mb.root, 60, 0, 65535, 0);
    if (s_mb.hrAddrSpin) {
        XBoxLayout_addWidget(&s_mb.layHrTitle, (XWidget*)s_mb.hrAddrSpin);
        XObject_connect((XObject*)s_mb.hrAddrSpin,
                          (size_t)XSpinBox_valueChanged_signal(
                              (XSpinBox*)NULL),
                          (XObject*)s_mb.root, mb_masterHrAddrSlot,
                          XConnectionType_Direct);
    }
    s_mb.hrAddr = 0;
    s_mb.hrCountSpin = mb_buildSpin(s_mb.root, 64, 0, 16, 16);
    if (s_mb.hrCountSpin) {
        XBoxLayout_addWidget(&s_mb.layHrTitle, (XWidget*)s_mb.hrCountSpin);
        XObject_connect((XObject*)s_mb.hrCountSpin,
                          (size_t)XSpinBox_valueChanged_signal(
                              (XSpinBox*)NULL),
                          (XObject*)s_mb.root, mb_masterHrCountSlot,
                          XConnectionType_Direct);
    }
    s_mb.applyHrBtn = XPushButton_create(s_mb.root, 0);
    if (s_mb.applyHrBtn) {
        XPushButton_setText_2(s_mb.applyHrBtn,
                              "\xE6\x8C\x89\xE7\x82\xB9\xE6\x95\xB0\xE9\x87"
                              "\x8D\xE5\xBB\xBA"); /* 按点数重建 */
        XWidget_setFixedWidth((XWidget*)s_mb.applyHrBtn, 110);
        XWidget_setFixedHeight((XWidget*)s_mb.applyHrBtn, 26);
        XObject_connect_2((XObject*)s_mb.applyHrBtn,
                          XSignal(XAbstractButton_clicked_signal),
                          mb_masterHrCountSlot);
        XWidget_show((XWidget*)s_mb.applyHrBtn);
        XBoxLayout_addWidget(&s_mb.layHrTitle, (XWidget*)s_mb.applyHrBtn);
    }
    s_mb.hrFmtCombo = XComboBox_create(s_mb.root, 0);
    if (s_mb.hrFmtCombo) {
        XComboBox_addItem_2(s_mb.hrFmtCombo,
                "16\xE8\xBF\x9B\xE5\x88\xB6"); /* 16进制 */
        XComboBox_addItem_2(s_mb.hrFmtCombo,
                "10\xE8\xBF\x9B\xE5\x88\xB6"); /* 10进制 */
        XComboBox_setCurrentIndex(s_mb.hrFmtCombo, 0);
        XWidget_setFixedWidth((XWidget*)s_mb.hrFmtCombo, 76);
        XWidget_setFixedHeight((XWidget*)s_mb.hrFmtCombo, 24);
        XObject_connect_2((XObject*)s_mb.hrFmtCombo,
                          XSignal(XComboBox_activated_signal),
                          mb_masterHrFmtSlot);
        XWidget_show((XWidget*)s_mb.hrFmtCombo);
        XBoxLayout_addWidget(&s_mb.layHrTitle, (XWidget*)s_mb.hrFmtCombo);
    }
    s_mb.hrHex = 1;
    mb_rowPack(&s_mb.layHrTitle);
    /* 可写：主站 HR 值格双击=FC6 写。 */
    mb_slaveBuildRegTable(s_mb.root, &s_mb.hrTable, 16, s_mb.root,
                          s_mb.hrHex, mb_masterHrCellChanged, 1);
    if (s_mb.hrTable)
        XBoxLayout_addWidget(&s_mb.layRoot, (XWidget*)s_mb.hrTable);
    s_mb.hrCount = 16;
    /* [2026-10-28 纵向布局收口] 表格行数少时余白不再均摊到上部各行
     * （XBoxLayout 无 stretch 时按全部条目均分，图 2 症状根源）：尾部
     * 收一个 stretch，内容恒从上往下堆叠，余白全留底部。 */
    XBoxLayout_addStretch(&s_mb.layRoot, 1);
    /* 装配收口：内容根挂布局器；内容根作 scroll 内容件（水平 AlwaysOff,
     * 竖条 AsNeeded=全页唯一滚动条；超高由竖滚承担）。 */
    XWidget_setLayout(s_mb.pageRoot, (XLayout*)&s_mb.layRoot);
    XAbstractScrollArea_setHorizontalScrollBarPolicy(
        (XAbstractScrollArea*)s_mb.scroll, XScrollBarPolicy_AlwaysOff);
    XScrollArea_setWidget(s_mb.scroll, s_mb.pageRoot);
    /* [程序化数量] env XGUI_DEMO_MB_COUNT=n：IR/HR 两表数量 SpinBox 同置
       n 并触发扩缩（动态行的程序化验证通道）。 */
    {
        char cntEnv[32];
        mb_envCopy(cntEnv, sizeof(cntEnv), "XGUI_DEMO_MB_COUNT");
        if (cntEnv[0] && s_mb.irCountSpin && s_mb.hrCountSpin) {
            int n = atoi(cntEnv);
            if (n >= 1 && n <= 16) {
                XSpinBox_setValue(s_mb.irCountSpin, n);
                XSpinBox_setValue(s_mb.hrCountSpin, n);
                mb_masterIrCountSlot(NULL, NULL);
                mb_masterHrCountSlot(NULL, NULL);
                XPrintf("XGuiWindowDemo: modbus count=%d (IR/HR rows)\n", n);
            }
        }
    }
    /* [485 长稳诊断 2026-12-01] env XGUI_DEMO_MB_REGPOLL=0：关闭 IR/HR
     * 相轮询（只留 DI/COIL）。真机 2DI+2DO 继电器模块不支持寄存器读，
     * 每轮两相各白等 4s 超时会把 DI/DO 的有效请求压到 1/5；长稳压测
     * 需要高频只打支持的相。 */
    {
        char regEnv[16];
        mb_envCopy(regEnv, sizeof(regEnv), "XGUI_DEMO_MB_REGPOLL");
        if (regEnv[0] && strcmp(regEnv, "0") == 0) {
            s_mb.irCount = 0;
            s_mb.hrCount = 0;
            XPrintf("XGuiWindowDemo: modbus regpoll=off (DI/COIL only)\n");
        }
    }
    mb_masterRebuildGrids();
    /* 两表首拍定尺（fit 链随后每拍跟随；宽度未定走最小可读宽兜底）。 */
    mb_masterRegSyncViewport();

    /* [串口模式联调] env XGUI_DEMO_MB_SERIAL=1：把通道切到串口 RTU
     * （等价用户选择 combo 第 2 项，走 activated 槽完整路径），供串口
     * 模式截图/回归与 485 联调。env XGUI_DEMO_MB_SERIAL_PORT=COM17：
     * 指定下拉里的端口名（485 转换器口常不是枚举首项）。
     * [顺序约束 2026-10-28] 本块必须早于 AUTOSTART 块——自动连接读的是
     * **当下**的通道与端口下拉值，晚切通道则连接走的是 TCP。 */
    {
        char serialEnv[32];
        char serialPortEnv[64];
        char baudEnv[32];
        mb_envCopy(serialEnv, sizeof(serialEnv), "XGUI_DEMO_MB_SERIAL");
        mb_envCopy(serialPortEnv, sizeof(serialPortEnv),
                   "XGUI_DEMO_MB_SERIAL_PORT");
        mb_envCopy(baudEnv, sizeof(baudEnv), "XGUI_DEMO_MB_BAUD");
        if (baudEnv[0] && s_mb.serialBaudCombo) {
            int b = atoi(baudEnv);
            if (b > 0) {
                char buf[16];
                int idx = -1;
                int i;
                int n = XComboBox_count(s_mb.serialBaudCombo);
                snprintf(buf, sizeof(buf), "%d", b);
                for (i = 0; i < n; ++i) {
                    const char* item =
                        XComboBox_itemText_2(s_mb.serialBaudCombo, i);
                    if (item && strcmp(item, buf) == 0) { idx = i; break; }
                }
                if (idx < 0) {
                    XComboBox_addItem_2(s_mb.serialBaudCombo, buf);
                    idx = XComboBox_count(s_mb.serialBaudCombo) - 1;
                }
                XComboBox_setCurrentIndex(s_mb.serialBaudCombo, idx);
            }
        }
        if (serialPortEnv[0] && s_mb.serialNameCombo)
            mb_serialComboSelect(s_mb.serialNameCombo, serialPortEnv);
        if (serialEnv[0] && strcmp(serialEnv, "0") != 0 &&
            s_mb.channelCombo) {
            XComboBox_setCurrentIndex(s_mb.channelCombo, MB_MASTER_RTU);
            mb_masterChannelSlot(NULL, NULL);
            XPrintf("XGuiWindowDemo: modbus channel=RTU (serial mode) serial=%s\n",
                    s_mb.serialNameCombo
                        ? XComboBox_currentText_2(s_mb.serialNameCombo)
                        : "(none)");
        }
    }
    /* [端到端联调入口] env XGUI_DEMO_MB_AUTOCONNECT=1：程序化点连接按钮
     * （XAbstractButton_click=用户点击等价路径，复用连接按钮槽），供
     * 观测轮复现只用连接动作不带角色脚本。AUTOSTART 角色在场时让位，
     * 防止同一按钮被连点两次（连上又断开）。 */
    {
        char autoConn[8];
        char autoRoleGate[32];
        mb_envCopy(autoConn, sizeof(autoConn), "XGUI_DEMO_MB_AUTOCONNECT");
        mb_envCopy(autoRoleGate, sizeof(autoRoleGate), "XGUI_DEMO_MB_AUTOSTART");
        if (autoConn[0] && strcmp(autoConn, "0") != 0 &&
            !(autoRoleGate[0] && (strcmp(autoRoleGate, "master") == 0 ||
                                  strcmp(autoRoleGate, "regread") == 0 ||
                                  strcmp(autoRoleGate, "disconnect") == 0)) &&
            s_mb.connectBtn) {
            XAbstractButton_click((XAbstractButton*)s_mb.connectBtn);
            XPrintf("XGuiWindowDemo: modbus autoconnect done\n");
        }
    }
    /* [端到端联调入口] env XGUI_DEMO_MB_AUTOSTART=master：构建后程序化
     * 连接（XAbstractButton_click 走完整激活流程；回环联调用）。
     * env XGUI_DEMO_MB_DO=索引列表(逗号分隔)：连接后 2 秒逐个勾选 DO——
     * 手动开关输出的程序化等效路径（XAbstractButton_click）。
     * [2026-10-24] regread 角色保留只连不读：寄存器区已常驻轮询，无手
     * 动读按钮可点。 */
    {
        char autoRole[32];
        mb_envCopy(autoRole, sizeof(autoRole), "XGUI_DEMO_MB_AUTOSTART");
        if (autoRole[0] && (strcmp(autoRole, "master") == 0 ||
                         strcmp(autoRole, "regread") == 0 ||
                         strcmp(autoRole, "disconnect") == 0) &&
            s_mb.connectBtn) {
            XAbstractButton_click((XAbstractButton*)s_mb.connectBtn);
            XPrintf("XGuiWindowDemo: modbus autostart %s done\n", autoRole);
        }
        {
            /* [断开回归联调] env=XGUI_DEMO_MB_AUTOSTART=disconnect：
             * 连接后 5 秒程序化点断开（用户点击的等价路径）。 */
            char doEnv[64];
            mb_envCopy(doEnv, sizeof(doEnv), "XGUI_DEMO_MB_DO");
            if (doEnv[0] && strcmp(doEnv, "all") == 0 && s_mb.allOnBtn) {
                /* 全开回归：5 秒后程序化点「全开」。 */
                XTimer* ta = XTimer_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
                if (ta) {
                    XTimer_setInterval(ta, 5000);
                    XTimer_setTimerCallback(ta, mb_masterDoAutoSlot);
                    XTimer_setUserData(ta, NULL);
                    XTimer_start_base(ta);
                    s_mb.doAutoList = XString_create_utf8("all");
                    s_mbDoAutoTimer = ta;
                }
            } else if (doEnv[0] && s_mb.outCount > 0) {
                /* 2 秒后逐个勾选（等首轮连接建立）。 */
                XTimer* t = XTimer_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
                if (t) {
                    XTimer_setInterval(t, 2000);
                    XTimer_setTimerCallback(t, mb_masterDoAutoSlot);
                    XTimer_setUserData(t, NULL);
                    XTimer_start_base(t);
                    s_mb.doAutoList = XString_create_utf8(doEnv);
                    s_mbDoAutoTimer = t;
                }
            }
        }
    }
    /* [断开回归联调] env AUTOSTART=disconnect：连接后 5 秒程序化点断开
     * （XAbstractButton_click=用户点击等价路径；回归断开 UAF 用）。 */
    {
        char autoRole2[32];
        mb_envCopy(autoRole2, sizeof(autoRole2), "XGUI_DEMO_MB_AUTOSTART");
        if (autoRole2[0] && strcmp(autoRole2, "disconnect") == 0 &&
            s_mb.connectBtn) {
            XTimer* t = XTimer_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
            if (t) {
                XTimer_setInterval(t, 5000);
                XTimer_setTimerCallback(t, mb_masterDisconnectAutoSlot);
                XTimer_setUserData(t, NULL);
                XTimer_start_base(t);
                s_mb.disconnectTimer = t;
            }
        }
    }
    /* [10-19 对齐从站] 堆叠条目=页宿主(几何由堆叠分配;scroll 在其内
     * 铺满)。返回内容根会使页宿主永不在堆叠、几何永不分配(实测
     * scroll 卡 184x150)。 */
    return (XWidget*)s_mb.pageHost;
}

int demo_page_modbus_master_autotest(XWidget* page)
{
    /* 契约口径：非阻塞自检——只验控件存在与状态一致性，不发真实请求。 */
    if (!page) return -1;
    {
        int failures = 0;
        if (!s_mb.channelCombo || !s_mb.connectBtn || !s_mb.unitSpin)
           ++failures;
        if (!s_mb.inCountSpin || !s_mb.outCountSpin || !s_mb.pollSpin)
           ++failures;
        if (s_mb.device)++failures; /* 构建后应未连接。 */
        /* [布局容器化 2026-10-17] 原几何相交断言改容器口径：行标签可见、
         * 输入框随布局分得非零尺寸、父子关系挂页根（坐标排布已移交
         * 布局器，读坐标不再构成契约）。 */
        if (!s_mb.tcpLbl || !XWidget_isVisible((XWidget*)s_mb.tcpLbl))
           ++failures;
        if (!s_mb.tcpAddrEdit ||
            XWidget_width((XWidget*)s_mb.tcpAddrEdit) <= 0 ||
            XWidget_height((XWidget*)s_mb.tcpAddrEdit) <= 0 ||
            XWidget_parentWidget((XWidget*)s_mb.tcpAddrEdit) !=
                s_mb.pageRoot) /* [10-19] 挂内容根(page=堆叠条目=页宿主)。 */
           ++failures;
        /* ---- [主站 IR 只读 2026-10-29 用户裁定] 输入寄存器表恒观察面：
         *  表级编辑门禁关（双击/F2/Enter/任意键四入口全拦）+ 值格不进
         *  编辑器。HR 表仍可写，编辑器开合/提交/规范化/防误改回写全链
         *  在 HR 上照旧端到端锁。 ---- */
        if (s_mb.irTable && s_mb.hrTable) {
            XAbstractItemView* irv = &s_mb.irTable->m_base.m_base;
            XAbstractItemView* hrv = &s_mb.hrTable->m_base.m_base;
            /* IR 只读、HR 可写（两张表语义相反，逐表断言防串）。 */
            if (XAbstractItemView_itemsEditable(irv))++failures;
            if (!XAbstractItemView_itemsEditable(hrv))++failures;
            /* IR 任意格都不得进编辑：地址列/值列、首行/末行、程序化
             * edit() 亦拒（四入口同一 ShouldEdit 门禁）。 */
            {
                int rr = XTableWidget_rowCount(s_mb.irTable);
                int r;
                if (rr > 0) {
                    if (XAbstractItemView_edit(irv, 0, 0))++failures;
                    if (XAbstractItemView_edit(irv, 0, 1))++failures;
                    if (XAbstractItemView_edit(irv, rr - 1, 0))++failures;
                    if (XAbstractItemView_edit(irv, rr - 1, 1))++failures;
                }
                for (r = 0; r < XTableWidget_rowCount(s_mb.hrTable); ++r) {
                    const XTableWidgetItem* ai =
                        XTableWidget_item(s_mb.hrTable, r, 0);
                    uint32_t f = XTableWidgetItem_flags(ai);
                    if (!ai || (f & XItemFlag_ItemIsEditable))
                       ++failures; /* 可写表的地址格也必须显式只读。 */
                }
            }
            if (XAbstractItemView_edit(hrv, 0, 1) && hrv->m_editor) {
                XKeyEvent* ke = XKeyEvent_create_ex(
                    XCLASS_DEFAULT_MEMORY_TYPE, XEVENT_TYPE_KEY_PRESS,
                    (int)XKey_Return, 0);
                XLineEdit_setText((XLineEdit*)hrv->m_editor, "7b");
                if (ke) {
                    XObject_event_base((XObject*)hrv->m_editor,
                                       (XEvent*)ke);
                    XClassDelete((XEvent*)ke);
                }
                if (XAbstractItemView_isEditing(hrv))++failures;
                {
                    const char* cellText =
                        xTwTextUtf8(s_mb.hrTable, 0, 1);
                    if (!cellText || strcmp(cellText, "0x007B") != 0)
                       ++failures;
                }
                /* 地址列防误改：写坏文本→桥回写正确地址（=行号 0 基）。 */
                xTwSetTextUtf8(s_mb.hrTable, 0, 0, "0xDEAD");
                {
                    const char* addrText =
                        xTwTextUtf8(s_mb.hrTable, 0, 0);
                    if (!addrText || strcmp(addrText, "0x0000") != 0)
                       ++failures;
                }
            } else {
               ++failures;
            }
            /* [2026-10-24 显示格式] 切 10 进制档：编辑解析/规范化随档；
               切回 16 进制：现表重排（99 → 0x0063）。写路径在可写表
               （HR）上验；IR 只验重排（只读表同样要跟格式档走）。 */
            if (s_mb.hrFmtCombo) {
                XComboBox_setCurrentIndex(s_mb.hrFmtCombo, 1);
                mb_masterHrFmtSlot(NULL, NULL);
                if (XAbstractItemView_edit(hrv, 0, 1) && hrv->m_editor) {
                    XKeyEvent* ke = XKeyEvent_create_ex(
                        XCLASS_DEFAULT_MEMORY_TYPE, XEVENT_TYPE_KEY_PRESS,
                        (int)XKey_Return, 0);
                    XLineEdit_setText((XLineEdit*)hrv->m_editor, "99");
                    if (ke) {
                        XObject_event_base((XObject*)hrv->m_editor,
                                           (XEvent*)ke);
                        XClassDelete((XEvent*)ke);
                    }
                    {
                        const char* cellText =
                            xTwTextUtf8(s_mb.hrTable, 0, 1);
                        if (!cellText || strcmp(cellText, "99") != 0)
                           ++failures; /* 10 进制档规范化。 */
                    }
                } else {
                   ++failures;
                }
                XComboBox_setCurrentIndex(s_mb.hrFmtCombo, 0);
                mb_masterHrFmtSlot(NULL, NULL);
                {
                    const char* cellText =
                        xTwTextUtf8(s_mb.hrTable, 0, 1);
                    if (!cellText || strcmp(cellText, "0x0063") != 0)
                       ++failures; /* 切回 16 进制重排。 */
                }
            }
            /* [2026-10-24 起始地址] 改基址→地址列整列重写（行 i=起始+i）；
               恢复 0 基。 */
            if (s_mb.irAddrSpin) {
                XSpinBox_setValue(s_mb.irAddrSpin, 0x0F00);
                mb_masterIrAddrSlot(NULL, NULL);
                {
                    const char* a0 = xTwTextUtf8(s_mb.irTable, 0, 0);
                    const char* a1 = xTwTextUtf8(s_mb.irTable, 1, 0);
                    if (!a0 || strcmp(a0, "0x0F00") != 0)
                       ++failures;
                    if (!a1 || strcmp(a1, "0x0F01") != 0)
                       ++failures;
                }
                XSpinBox_setValue(s_mb.irAddrSpin, 0);
                mb_masterIrAddrSlot(NULL, NULL);
                {
                    const char* a0 = xTwTextUtf8(s_mb.irTable, 0, 0);
                    if (!a0 || strcmp(a0, "0x0000") != 0)
                       ++failures;
                }
            }
        }
        return failures;
    }
}


XCLASS_DEFINE_BEGING(MbSlaveRoot)
XCLASS_DEFINE_EXTEND_END(MbSlaveRoot, XWidget)

/** @brief 从站内容根控件：resize 后先激活页根布局再重解算四区档位。
 *  [10-18 二次追加] 本件退居 scroll 内容件（页堆叠条目= scroll），
 *  宽由 fitScrollContent 设为视口宽——本钩子随之被触发（setGeometry
 *  内部先 activate 再派发 RESIZE），完成换行灯格/表几何重解算。 */
typedef struct MbSlaveRoot
{
    XWidget m_base;      /**< XWidget 基类；必须是第一个成员。 */
} MbSlaveRoot;

static void VMbSlaveRoot_resizeEvent(XWidget* self, XEvent* event)
{
    (void)event;
    if (!self) return;
    if (XWidget_layout(self))
        XLayout_activate(XWidget_layout(self));
    mb_slaveSyncViewport();
}

XVtable* MbSlaveRoot_class_init(void)
{
    XVTABLE_INIT_DEFAULT(MbSlaveRoot)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent, VMbSlaveRoot_resizeEvent);
    return XVTABLE_DEFAULT;
}

/** @brief 构建从站内容根（带 resize 重解算钩子的 XWidget 子类实例）。 */
static XWidget* mb_slaveCreateRoot(XWidget* parent)
{
    MbSlaveRoot* root = (MbSlaveRoot*)XMalloc_System(sizeof(MbSlaveRoot));
    if (!root) return (XWidget*)0;
    XMemset(root, 0, sizeof(*root));
    XWidget_init(&root->m_base, parent, 0);
    XClassSetVtable(root, MbSlaveRoot);
    return &root->m_base;
}

/* ==================== 整页竖滚区（全页唯一滚动条） ====================
 * [10-18 二次追加·滚动条纪律] 页根包一个只竖滚的 XScrollArea 挂入页
 * 堆叠：水平条 AlwaysOff、竖条 AsNeeded（默认）；内容宽恒=视口宽
 * （水平跟随不滚），内容高=内容首选高（超高只出右侧一条竖滚条）。
 * [滚动壳下沉 2026-10-29] 内容几何与滚动范围归框架：widgetResizable
 * (true) 下框架按视口与内容合计首选/合计最小取大回写内容尺寸并驱动
 * 滚动范围（XScrollArea.c xsa_updateWidgetGeometry resizable 分支，
 * 自带两遍收敛与重入挡位）；提示在无几何事件前提下变化时（灯格换行/
 * 表定尺/点数重建）由 syncViewport/regSync 尾调
 * XScrollArea_updateWidgetGeometry 触发一次框架重排版。原
 * MbSlaveScroll 子类（resizeEvent→fit 自管内容宽高+onFit 回调）整族
 * 删除；主站表解算改挂内容根 resizeEvent（MbMasterContent，与从站
 * MbSlaveRoot 同构）。 */

/** @brief 构建整页竖滚区（普通 XScrollArea，widgetResizable(true)）。 */
static XWidget* mb_slaveCreateScroll(XWidget* parent)
{
    XScrollArea* scroll = XScrollArea_create(parent, 0);
    if (!scroll) return (XWidget*)0;
    XScrollArea_setWidgetResizable(scroll, true);
    return (XWidget*)scroll;
}

XWidget* demo_page_modbus_slave_build(XWidget* parent,
                                      DemoPageStatusFn statusFn, void* user)
{
    XLabel* title = NULL;
    (void)statusFn; (void)user;

    XMemset(&s_mbSlave, 0, sizeof(s_mbSlave));
    s_mbSlave.inCount = 8;
    s_mbSlave.outCount = 8;
    /* [10-18 三次追加] 寄存器默认行数 16（SpinBox 1..256 可调）。 */
    s_mbSlave.irCount = MB_SLAVE_REG_ROWS;
    s_mbSlave.hrCount = MB_SLAVE_REG_ROWS;

    if (!parent) return (XWidget*)0;
    {
        /* [10-18 二次追加] 页堆叠条目 = scroll（整页竖滚区，见
         * MbSlaveScroll 注释）；内容根（root/pageRoot）作 scroll 内容件，
         * 页内排布由其 XBoxLayout 分配（build 一次装配，resize→activate
         * 自动重排 + 重解算档位）。 */
        XWidget* scrollRoot = mb_slaveCreateScroll(parent);
        XWidget* pageRoot;
        if (!scrollRoot) return (XWidget*)0;
        pageRoot = mb_slaveCreateRoot(scrollRoot);
        if (!pageRoot) {
            XObject_deleteLater(scrollRoot);
            return (XWidget*)0;
        }
        s_mbSlave.scroll = (XScrollArea*)scrollRoot;
        s_mbSlave.pageRoot = pageRoot;
        s_mbSlave.root = pageRoot;
    }

    /* 内容根纵向主布局：边距 12/8/12/8，间距 4；条目 3 = dataArea。
     * [10-18 二次追加] 内容高=布局首选高（fitScrollContent 依此定高），
     * 无 stretch 条目——全部段高确定（行高 24 + 满高表），超高由竖滚。 */
    XBoxLayout_init(&s_mbSlave.layRoot, XBoxLayoutDirection_TopToBottom);
    XLayout_setContentsMargins((XLayout*)&s_mbSlave.layRoot, 12, 8, 12, 8);
    XLayout_setSpacing((XLayout*)&s_mbSlave.layRoot, 4);

    /* 条目 0：标题行。 */
    mb_buildLabel(s_mbSlave.root,
                  "Modbus \xE4\xBB\x8E\xE7\xAB\x99\xE8\xB0\x83\xE8\xAF\x95",
                  300, &title); /* Modbus 从站调试 */
    if (title) {
        XLabel_setTextPixelSize(title, 16);
        XBoxLayout_addWidget(&s_mbSlave.layRoot, (XWidget*)title);
    }

    /* 条目 1：参数合并行（[10-18 用户追加规格④] 原通道/监听端口/串口/
     * 本站地址四行并一行——右边太空）。随通道显隐的控件条目在隐藏时
     * 主轴分配取 0 宽（XLayoutItem.c:229 isEmpty ⇒ XBoxLayout.c:461
     * size=0），TCP/串口切换行内自折叠，不占位。 */
    mb_rowInit(&s_mbSlave.layChannel, &s_mbSlave.layRoot,
               XBoxLayoutDirection_LeftToRight);
    {
        XLabel* lbl = NULL;
        mb_buildLabel(s_mbSlave.root, "\xE9\x80\x9A\xE9\x81\x93", 56, &lbl);
                        /* 通道 */
        if (lbl) XBoxLayout_addWidget(&s_mbSlave.layChannel, (XWidget*)lbl);
    }
    s_mbSlave.channelCombo = mb_buildChannelCombo(s_mbSlave.root, 120);
    if (s_mbSlave.channelCombo)
        XBoxLayout_addWidget(&s_mbSlave.layChannel,
                             (XWidget*)s_mbSlave.channelCombo);
    XBoxLayout_addSpacing(&s_mbSlave.layChannel, 12);
    mb_buildLabel(s_mbSlave.root,
                  "\xE7\x9B\x91\xE5\x90\xAC\xE7\xAB\xAF\xE5\x8F\xA3",
                  84, &s_mbSlave.tcpLbl); /* 监听端口 */
    if (s_mbSlave.tcpLbl)
        XBoxLayout_addWidget(&s_mbSlave.layChannel,
                             (XWidget*)s_mbSlave.tcpLbl);
    s_mbSlave.tcpPortEdit = XLineEdit_create(s_mbSlave.root, 0);
    if (s_mbSlave.tcpPortEdit) {
        XLineEdit_setText(s_mbSlave.tcpPortEdit, "15020");
        XWidget_setFixedWidth((XWidget*)s_mbSlave.tcpPortEdit, 100);
        XWidget_setFixedHeight((XWidget*)s_mbSlave.tcpPortEdit, 24);
        XWidget_show((XWidget*)s_mbSlave.tcpPortEdit);
        XBoxLayout_addWidget(&s_mbSlave.layChannel,
                             (XWidget*)s_mbSlave.tcpPortEdit);
    }
    mb_buildLabel(s_mbSlave.root, "\xE4\xB8\xB2\xE5\x8F\xA3", 56,
                  &s_mbSlave.serialLbl); /* 串口 */
    if (s_mbSlave.serialLbl) {
        XWidget_setVisible((XWidget*)s_mbSlave.serialLbl, false);
        XBoxLayout_addWidget(&s_mbSlave.layChannel,
                             (XWidget*)s_mbSlave.serialLbl);
    }
    /* 串口名下拉：每次弹出前经 XSerialPortInfo 重枚举（见 MbSerialCombo）。 */
    s_mbSlave.serialNameCombo = mb_buildSerialCombo(s_mbSlave.root, 130);
    if (s_mbSlave.serialNameCombo) {
        XWidget_setVisible((XWidget*)s_mbSlave.serialNameCombo, false);
        XBoxLayout_addWidget(&s_mbSlave.layChannel,
                             (XWidget*)s_mbSlave.serialNameCombo);
    }
    s_mbSlave.serialBaudCombo = mb_buildBaudCombo(s_mbSlave.root, 80);
    if (s_mbSlave.serialBaudCombo) {
        XWidget_setVisible((XWidget*)s_mbSlave.serialBaudCombo, false);
        XBoxLayout_addWidget(&s_mbSlave.layChannel,
                             (XWidget*)s_mbSlave.serialBaudCombo);
    }
    XBoxLayout_addSpacing(&s_mbSlave.layChannel, 12);
    {
        XLabel* lbl = NULL;
        mb_buildLabel(s_mbSlave.root,
                      "\xE6\x9C\xAC\xE7\xAB\x99\xE5\x9C\xB0\xE5\x9D\x80",
                      80, &lbl); /* 本站地址 */
        if (lbl) XBoxLayout_addWidget(&s_mbSlave.layChannel, (XWidget*)lbl);
    }
    s_mbSlave.unitSpin = mb_buildSpin(s_mbSlave.root, 60, 1, 247, 1);
    if (s_mbSlave.unitSpin)
        XBoxLayout_addWidget(&s_mbSlave.layChannel,
                             (XWidget*)s_mbSlave.unitSpin);
    mb_rowPack(&s_mbSlave.layChannel);
    XObject_connect_2((XObject*)s_mbSlave.channelCombo,
                      XSignal(XComboBox_activated_signal),
                      mb_slaveOnChannelChanged);

    /* 条目 2：启动/状态/统计行（按钮 28、标签 22；页根上部不动）。 */
    mb_rowInit(&s_mbSlave.layStart, &s_mbSlave.layRoot,
               XBoxLayoutDirection_LeftToRight);
    s_mbSlave.startBtn = XPushButton_create(s_mbSlave.root, 0);
    if (s_mbSlave.startBtn) {
        XPushButton_setText_2(s_mbSlave.startBtn,
                              "\xE5\x90\xAF\xE5\x8A\xA8"); /* 启动 */
        XWidget_setFixedWidth((XWidget*)s_mbSlave.startBtn, 90);
        XWidget_setFixedHeight((XWidget*)s_mbSlave.startBtn, 28);
        XObject_connect_2((XObject*)s_mbSlave.startBtn,
                          XSignal(XAbstractButton_clicked_signal),
                          mb_slaveStartSlot);
        XWidget_show((XWidget*)s_mbSlave.startBtn);
        XBoxLayout_addWidget(&s_mbSlave.layStart,
                             (XWidget*)s_mbSlave.startBtn);
    }
    XBoxLayout_addSpacing(&s_mbSlave.layStart, 10);
    s_mbSlave.stateLabel = XLabel_create(s_mbSlave.root, 0);
    if (s_mbSlave.stateLabel) {
        XLabel_setText_2(s_mbSlave.stateLabel,
                         "\xE5\xB7\xB2\xE5\x81\x9C\xE6\xAD\xA2"); /* 已停止 */
        XWidget_setFixedWidth((XWidget*)s_mbSlave.stateLabel, 120);
        XWidget_setFixedHeight((XWidget*)s_mbSlave.stateLabel, 22);
        XWidget_show((XWidget*)s_mbSlave.stateLabel);
        XBoxLayout_addWidget(&s_mbSlave.layStart,
                             (XWidget*)s_mbSlave.stateLabel);
    }
    XBoxLayout_addSpacing(&s_mbSlave.layStart, 10);
    s_mbSlave.statLabel = XLabel_create(s_mbSlave.root, 0);
    if (s_mbSlave.statLabel) {
        XLabel_setText_2(s_mbSlave.statLabel,
                         "\xE5\x86\x99\xE4\xBA\x8B\xE4\xBB\xB6: 0  "
                         "\xE8\xAF\xBB\xE4\xBA\x8B\xE4\xBB\xB6: 0");
                         /* 写事件: 0  读事件: 0 */
        /* [读事件计数 2026-10-30] 宽度 150→230：两计数并排（写事件 + 读
         * 事件）。宽档行总宽 = 90(启动)+10+120(状态)+10+230=460 ≤ 800 档
         * 门槛；紧凑档整行翻纵向，单枚标签 230 < 页宽不裁。 */
        XWidget_setFixedWidth((XWidget*)s_mbSlave.statLabel, 230);
        XWidget_setFixedHeight((XWidget*)s_mbSlave.statLabel, 22);
        XWidget_show((XWidget*)s_mbSlave.statLabel);
        XBoxLayout_addWidget(&s_mbSlave.layStart,
                             (XWidget*)s_mbSlave.statLabel);
    }
    mb_rowPack(&s_mbSlave.layStart);

    /* ---- 条目 3：数据区（全宽纵向四段式）----
     * dataArea 走「控件 + setLayout」路径；layData 恒纵向，八条目平铺：
     * DI 标题行/DI 灯格宿主/DO 标题行/DO 灯格宿主/IR 标题行/IR 表/
     * HR 标题行/HR 表。四条标题行都是未绑控件的子布局（addLayout 合法）；
     * 宿主与两表是控件条目，不再
     * 套「列容器」中间层（每层只有「控件+自己的布局」一跳，规避
     * activate 不级联与内层坐标系错位的实测坑，见 applyRegGeometry
     * 注释）。[10-18 二次追加] 无 stretch 条目、无滚动壳：段高全部
     * 确定（标题行 24 + 宿主 行数×22 + 满高表），超高由整页竖滚承担。 */
    s_mbSlave.dataArea = XWidget_create(s_mbSlave.root, 0);
    if (s_mbSlave.dataArea) {
        XBoxLayout_init(&s_mbSlave.layData, XBoxLayoutDirection_TopToBottom);
        XLayout_setSpacing((XLayout*)&s_mbSlave.layData, 4);
        XWidget_setLayout(s_mbSlave.dataArea, (XLayout*)&s_mbSlave.layData);
        XWidget_show(s_mbSlave.dataArea);
        XBoxLayout_addWidget(&s_mbSlave.layRoot, s_mbSlave.dataArea);

        /* ---- 段① DI：标题行（标题+点数 SpinBox+按点数重建(输入)
         * +DI全开/DI全关）---- 行内控件创建时父即 dataArea（C3：行布局
         * 控件条目不 reparent，挂接时 linkItem 见父子一致则不动）。 */
        mb_rowInit(&s_mbSlave.layDiTitle, &s_mbSlave.layData,
                   XBoxLayoutDirection_LeftToRight);
        {
            XLabel* lbl = NULL;
            mb_buildLabel(s_mbSlave.dataArea,
                          "\xE8\xBE\x93\xE5\x85\xA5\xE7\x82\xB9 DI"
                          "(\xE7\x82\xB9\xE5\x87\xBB\xE7\xBD\xAE\xE4\xBD\x8D)",
                          180, &lbl); /* 输入点 DI(点击置位) */
            if (lbl)
                XBoxLayout_addWidget(&s_mbSlave.layDiTitle,
                                     (XWidget*)lbl);
        }
        /* [联调 2026-10-19] env XGUI_DEMO_MB_SLAVE_IN/OUT 预置从站点数
         * （回环联调复现 16 点混合态用；缺省仍 8，同主站 IN/OUT 先例）。 */
        {
            char env[32];
            mb_envCopy(env, sizeof(env), "XGUI_DEMO_MB_SLAVE_IN");
            int v = env[0] ? atoi(env) : 8;
            if (v < 0 || v > 64) v = 8;
            s_mbSlave.inCountSpin = mb_buildSpin(s_mbSlave.dataArea, 60,
                                                 0, 64, v);
        }
        if (s_mbSlave.inCountSpin)
            XBoxLayout_addWidget(&s_mbSlave.layDiTitle,
                                 (XWidget*)s_mbSlave.inCountSpin);
        /* [10-18 用户追加规格⑤] 按点数重建(输入)：紧挨点数 SpinBox，
         * 与段②按钮分立双槽（sender 不可信契约，见 applyCounts 注释）。 */
        s_mbSlave.applyDiBtn = XPushButton_create(s_mbSlave.dataArea, 0);
        if (s_mbSlave.applyDiBtn) {
            XPushButton_setText_2(s_mbSlave.applyDiBtn,
                                  "\xE6\x8C\x89\xE7\x82\xB9\xE6\x95\xB0\xE9\x87"
                                  "\x8D\xE5\xBB\xBA"); /* 按点数重建 */
            XWidget_setFixedWidth((XWidget*)s_mbSlave.applyDiBtn, 110);
            XWidget_setFixedHeight((XWidget*)s_mbSlave.applyDiBtn, 26);
            XObject_connect_2((XObject*)s_mbSlave.applyDiBtn,
                              XSignal(XAbstractButton_clicked_signal),
                              mb_slaveApplyDiSlot);
            XWidget_show((XWidget*)s_mbSlave.applyDiBtn);
            XBoxLayout_addWidget(&s_mbSlave.layDiTitle,
                                 (XWidget*)s_mbSlave.applyDiBtn);
        }
        s_mbSlave.diAllOnBtn = XPushButton_create(s_mbSlave.dataArea, 0);
        if (s_mbSlave.diAllOnBtn) {
            XPushButton_setText_2(s_mbSlave.diAllOnBtn,
                                  "DI\xE5\x85\xA8\xE5\xBC\x80"); /* DI全开 */
            XWidget_setFixedWidth((XWidget*)s_mbSlave.diAllOnBtn, 72);
            XWidget_setFixedHeight((XWidget*)s_mbSlave.diAllOnBtn, 24);
            XObject_connect_2((XObject*)s_mbSlave.diAllOnBtn,
                              XSignal(XAbstractButton_clicked_signal),
                              mb_slaveDiAllOnSlot);
            XWidget_show((XWidget*)s_mbSlave.diAllOnBtn);
            XBoxLayout_addWidget(&s_mbSlave.layDiTitle,
                                 (XWidget*)s_mbSlave.diAllOnBtn);
        }
        s_mbSlave.diAllOffBtn = XPushButton_create(s_mbSlave.dataArea, 0);
        if (s_mbSlave.diAllOffBtn) {
            XPushButton_setText_2(s_mbSlave.diAllOffBtn,
                                  "DI\xE5\x85\xA8\xE5\x85\xB3"); /* DI全关 */
            XWidget_setFixedWidth((XWidget*)s_mbSlave.diAllOffBtn, 72);
            XWidget_setFixedHeight((XWidget*)s_mbSlave.diAllOffBtn, 24);
            XObject_connect_2((XObject*)s_mbSlave.diAllOffBtn,
                              XSignal(XAbstractButton_clicked_signal),
                              mb_slaveDiAllOffSlot);
            XWidget_show((XWidget*)s_mbSlave.diAllOffBtn);
            XBoxLayout_addWidget(&s_mbSlave.layDiTitle,
                                 (XWidget*)s_mbSlave.diAllOffBtn);
        }
        mb_rowPack(&s_mbSlave.layDiTitle);

        /* 段① 第二行：DI 灯格宿主（[10-18 二次追加·滚动条纪律] 滚动壳
         * 删除——圆圈换行铺排放得下整宽，宿主尺寸由 rebuild 按列数/
         * 行数重算；此处先给单行初始定尺防首拍度量回落 0（C7）。 */
        s_mbSlave.diGridHost = XWidget_create(s_mbSlave.dataArea, 0);
        if (s_mbSlave.diGridHost) {
            XSize hint;
            XWidget_setFixedWidth(s_mbSlave.diGridHost, 8 * MB_CELL_W);
            XWidget_setFixedHeight(s_mbSlave.diGridHost, MB_CELL_H);
            XSize_init(&hint, 8 * MB_CELL_W, MB_CELL_H);
            XWidget_setSizeHint(s_mbSlave.diGridHost, &hint);
            XWidget_show(s_mbSlave.diGridHost);
            XBoxLayout_addWidget(&s_mbSlave.layData, s_mbSlave.diGridHost);
        }

        /* ---- 段② DO：标题行（标题+点数 SpinBox+按点数重建(输出)
         * +全开/全关）---- */
        mb_rowInit(&s_mbSlave.layDoTitle, &s_mbSlave.layData,
                   XBoxLayoutDirection_LeftToRight);
        {
            XLabel* lbl = NULL;
            mb_buildLabel(s_mbSlave.dataArea,
                          "\xE8\xBE\x93\xE5\x87\xBA\xE7\x82\xB9 DO"
                          "(\xE7\x82\xB9\xE5\x87\xBB\xE7\xBF\xBB\xE8\xBD\xAC)",
                          180, &lbl); /* 输出点 DO(点击翻转) */
            if (lbl)
                XBoxLayout_addWidget(&s_mbSlave.layDoTitle,
                                     (XWidget*)lbl);
        }
        /* [联调 2026-10-19] env XGUI_DEMO_MB_SLAVE_OUT 同上（输出点数）。 */
        {
            char env[32];
            mb_envCopy(env, sizeof(env), "XGUI_DEMO_MB_SLAVE_OUT");
            int v = env[0] ? atoi(env) : 8;
            if (v < 0 || v > 64) v = 8;
            s_mbSlave.outCountSpin = mb_buildSpin(s_mbSlave.dataArea, 60,
                                                  0, 64, v);
        }
        if (s_mbSlave.outCountSpin)
            XBoxLayout_addWidget(&s_mbSlave.layDoTitle,
                                 (XWidget*)s_mbSlave.outCountSpin);
        /* [10-18 用户追加规格⑤] 按点数重建(输出)：与段①按钮分立双槽。 */
        s_mbSlave.applyDoBtn = XPushButton_create(s_mbSlave.dataArea, 0);
        if (s_mbSlave.applyDoBtn) {
            XPushButton_setText_2(s_mbSlave.applyDoBtn,
                                  "\xE6\x8C\x89\xE7\x82\xB9\xE6\x95\xB0\xE9\x87"
                                  "\x8D\xE5\xBB\xBA"); /* 按点数重建 */
            XWidget_setFixedWidth((XWidget*)s_mbSlave.applyDoBtn, 110);
            XWidget_setFixedHeight((XWidget*)s_mbSlave.applyDoBtn, 26);
            XObject_connect_2((XObject*)s_mbSlave.applyDoBtn,
                              XSignal(XAbstractButton_clicked_signal),
                              mb_slaveApplyDoSlot);
            XWidget_show((XWidget*)s_mbSlave.applyDoBtn);
            XBoxLayout_addWidget(&s_mbSlave.layDoTitle,
                                 (XWidget*)s_mbSlave.applyDoBtn);
        }
        s_mbSlave.allOnBtn = XPushButton_create(s_mbSlave.dataArea, 0);
        if (s_mbSlave.allOnBtn) {
            XPushButton_setText_2(s_mbSlave.allOnBtn,
                                  "\xE5\x85\xA8\xE5\xBC\x80"); /* 全开 */
            XWidget_setFixedWidth((XWidget*)s_mbSlave.allOnBtn, 64);
            XWidget_setFixedHeight((XWidget*)s_mbSlave.allOnBtn, 24);
            XObject_connect_2((XObject*)s_mbSlave.allOnBtn,
                              XSignal(XAbstractButton_clicked_signal),
                              mb_slaveAllOnSlot);
            XWidget_show((XWidget*)s_mbSlave.allOnBtn);
            XBoxLayout_addWidget(&s_mbSlave.layDoTitle,
                                 (XWidget*)s_mbSlave.allOnBtn);
        }
        s_mbSlave.allOffBtn = XPushButton_create(s_mbSlave.dataArea, 0);
        if (s_mbSlave.allOffBtn) {
            XPushButton_setText_2(s_mbSlave.allOffBtn,
                                  "\xE5\x85\xA8\xE5\x85\xB3"); /* 全关 */
            XWidget_setFixedWidth((XWidget*)s_mbSlave.allOffBtn, 64);
            XWidget_setFixedHeight((XWidget*)s_mbSlave.allOffBtn, 24);
            XObject_connect_2((XObject*)s_mbSlave.allOffBtn,
                              XSignal(XAbstractButton_clicked_signal),
                              mb_slaveAllOffSlot);
            XWidget_show((XWidget*)s_mbSlave.allOffBtn);
            XBoxLayout_addWidget(&s_mbSlave.layDoTitle,
                                 (XWidget*)s_mbSlave.allOffBtn);
        }
        mb_rowPack(&s_mbSlave.layDoTitle);

        /* 段② 第二行：DO 灯格宿主（同段①口径：无滚动壳，换行铺排）。 */
        s_mbSlave.doGridHost = XWidget_create(s_mbSlave.dataArea, 0);
        if (s_mbSlave.doGridHost) {
            XSize hint;
            XWidget_setFixedWidth(s_mbSlave.doGridHost, 8 * MB_CELL_W);
            XWidget_setFixedHeight(s_mbSlave.doGridHost, MB_CELL_H);
            XSize_init(&hint, 8 * MB_CELL_W, MB_CELL_H);
            XWidget_setSizeHint(s_mbSlave.doGridHost, &hint);
            XWidget_show(s_mbSlave.doGridHost);
            XBoxLayout_addWidget(&s_mbSlave.layData, s_mbSlave.doGridHost);
        }

        /* ---- 段③ 寄存器区：IR/HR 上下堆叠平铺进 layData（选择理由见
         * applyRegGeometry 注释：并排须水平中间容器+两层嵌套，且本框架
         * 表格在盒式布局条目不贡献可分配宽；上下堆叠表宽直接=整宽，
         * 套路同构、实现最简）。[10-18 二次追加] 无 stretch 条目：表
         * 满高全展开，几何由 syncViewport 每拍定尺重解算驱动，垂直超出
         * 由整页竖滚承担。[10-18 三次追加] 每表配段标题行（「输入寄存器
         * IR」/「保持寄存器 HR」+数量 SpinBox 1..256）——按线圈段同款
         * 「未绑控件子布局」定式（layDiTitle/layDoTitle 已验证同款可行，
         * 行内控件创建时父即 dataArea，C3）。---- */
        mb_rowInit(&s_mbSlave.layIrTitle, &s_mbSlave.layData,
                   XBoxLayoutDirection_LeftToRight);
        mb_buildLabel(s_mbSlave.dataArea,
                      "\xE8\xBE\x93\xE5\x85\xA5\xE5\xAF\x84\xE5\xAD\x98\xE5"
                      "\x99\xA8 IR", 150,
                      &s_mbSlave.irTitleLbl); /* 输入寄存器 IR */
        if (s_mbSlave.irTitleLbl)
            XBoxLayout_addWidget(&s_mbSlave.layIrTitle,
                                 (XWidget*)s_mbSlave.irTitleLbl);
        s_mbSlave.irCountSpin = mb_buildSpin(s_mbSlave.dataArea, 64, 0,
                                             MB_SLAVE_REG_MAX_ROWS,
                                             MB_SLAVE_REG_ROWS);
        if (s_mbSlave.irCountSpin) {
            XBoxLayout_addWidget(&s_mbSlave.layIrTitle,
                                 (XWidget*)s_mbSlave.irCountSpin);
            XObject_connect((XObject*)s_mbSlave.irCountSpin,
                              (size_t)XSpinBox_valueChanged_signal(
                                  (XSpinBox*)NULL),
                              (XObject*)s_mbSlave.root,
                              mb_slaveIrCountSlot,
                              XConnectionType_Direct);
        }
        /* [10-19 用户反馈] 寄存器区补「按点数重建」：与数量 SpinBox 同槽
         * （mb_slaveApplyRegCounts：setValueCount 保值+扩缩容挂件同步），
         * SpinBox 即时生效，按钮=显式触发点（数量框改动遗漏时的兜底）。 */
        s_mbSlave.applyIrBtn = XPushButton_create(s_mbSlave.dataArea, 0);
        if (s_mbSlave.applyIrBtn) {
            XPushButton_setText_2(s_mbSlave.applyIrBtn,
                                  "\xE6\x8C\x89\xE7\x82\xB9\xE6\x95\xB0\xE9\x87"
                                  "\x8D\xE5\xBB\xBA"); /* 按点数重建 */
            XWidget_setFixedWidth((XWidget*)s_mbSlave.applyIrBtn, 110);
            XWidget_setFixedHeight((XWidget*)s_mbSlave.applyIrBtn, 26);
            XObject_connect_2((XObject*)s_mbSlave.applyIrBtn,
                              XSignal(XAbstractButton_clicked_signal),
                              mb_slaveIrCountSlot);
            XWidget_show((XWidget*)s_mbSlave.applyIrBtn);
            XBoxLayout_addWidget(&s_mbSlave.layIrTitle,
                                 (XWidget*)s_mbSlave.applyIrBtn);
        }
        /* 值显示格式（2026-10-24）：默认 10 进制（沿用从站原行为）。 */
        s_mbSlave.irFmtCombo = XComboBox_create(s_mbSlave.dataArea, 0);
        if (s_mbSlave.irFmtCombo) {
            XComboBox_addItem_2(s_mbSlave.irFmtCombo,
                    "16\xE8\xBF\x9B\xE5\x88\xB6"); /* 16进制 */
            XComboBox_addItem_2(s_mbSlave.irFmtCombo,
                    "10\xE8\xBF\x9B\xE5\x88\xB6"); /* 10进制 */
            XComboBox_setCurrentIndex(s_mbSlave.irFmtCombo, 1);
            XWidget_setFixedWidth((XWidget*)s_mbSlave.irFmtCombo, 76);
            XWidget_setFixedHeight((XWidget*)s_mbSlave.irFmtCombo, 24);
            XObject_connect_2((XObject*)s_mbSlave.irFmtCombo,
                              XSignal(XComboBox_activated_signal),
                              mb_slaveIrFmtSlot);
            XWidget_show((XWidget*)s_mbSlave.irFmtCombo);
            XBoxLayout_addWidget(&s_mbSlave.layIrTitle,
                                 (XWidget*)s_mbSlave.irFmtCombo);
        }
        s_mbSlave.irHex = 0;
        mb_rowPack(&s_mbSlave.layIrTitle);
        mb_slaveBuildRegTable(s_mbSlave.dataArea, &s_mbSlave.irTable,
                              s_mbSlave.irCount, s_mbSlave.root,
                              s_mbSlave.irHex, mb_slaveIrCellChanged, 1);
        if (s_mbSlave.irTable)
            XBoxLayout_addWidget(&s_mbSlave.layData,
                                 (XWidget*)s_mbSlave.irTable);
        mb_rowInit(&s_mbSlave.layHrTitle, &s_mbSlave.layData,
                   XBoxLayoutDirection_LeftToRight);
        mb_buildLabel(s_mbSlave.dataArea,
                      "\xE4\xBF\x9D\xE6\x8C\x81\xE5\xAF\x84\xE5\xAD\x98\xE5"
                      "\x99\xA8 HR", 150,
                      &s_mbSlave.hrTitleLbl); /* 保持寄存器 HR */
        if (s_mbSlave.hrTitleLbl)
            XBoxLayout_addWidget(&s_mbSlave.layHrTitle,
                                 (XWidget*)s_mbSlave.hrTitleLbl);
        s_mbSlave.hrCountSpin = mb_buildSpin(s_mbSlave.dataArea, 64, 0,
                                             MB_SLAVE_REG_MAX_ROWS,
                                             MB_SLAVE_REG_ROWS);
        if (s_mbSlave.hrCountSpin) {
            XBoxLayout_addWidget(&s_mbSlave.layHrTitle,
                                 (XWidget*)s_mbSlave.hrCountSpin);
            XObject_connect((XObject*)s_mbSlave.hrCountSpin,
                              (size_t)XSpinBox_valueChanged_signal(
                                  (XSpinBox*)NULL),
                              (XObject*)s_mbSlave.root,
                              mb_slaveHrCountSlot,
                              XConnectionType_Direct);
        }
        /* [10-19 用户反馈] HR 段同款「按点数重建」。 */
        s_mbSlave.applyHrBtn = XPushButton_create(s_mbSlave.dataArea, 0);
        if (s_mbSlave.applyHrBtn) {
            XPushButton_setText_2(s_mbSlave.applyHrBtn,
                                  "\xE6\x8C\x89\xE7\x82\xB9\xE6\x95\xB0\xE9\x87"
                                  "\x8D\xE5\xBB\xBA"); /* 按点数重建 */
            XWidget_setFixedWidth((XWidget*)s_mbSlave.applyHrBtn, 110);
            XWidget_setFixedHeight((XWidget*)s_mbSlave.applyHrBtn, 26);
            XObject_connect_2((XObject*)s_mbSlave.applyHrBtn,
                              XSignal(XAbstractButton_clicked_signal),
                              mb_slaveHrCountSlot);
            XWidget_show((XWidget*)s_mbSlave.applyHrBtn);
            XBoxLayout_addWidget(&s_mbSlave.layHrTitle,
                                 (XWidget*)s_mbSlave.applyHrBtn);
        }
        s_mbSlave.hrFmtCombo = XComboBox_create(s_mbSlave.dataArea, 0);
        if (s_mbSlave.hrFmtCombo) {
            XComboBox_addItem_2(s_mbSlave.hrFmtCombo,
                    "16\xE8\xBF\x9B\xE5\x88\xB6"); /* 16进制 */
            XComboBox_addItem_2(s_mbSlave.hrFmtCombo,
                    "10\xE8\xBF\x9B\xE5\x88\xB6"); /* 10进制 */
            XComboBox_setCurrentIndex(s_mbSlave.hrFmtCombo, 1);
            XWidget_setFixedWidth((XWidget*)s_mbSlave.hrFmtCombo, 76);
            XWidget_setFixedHeight((XWidget*)s_mbSlave.hrFmtCombo, 24);
            XObject_connect_2((XObject*)s_mbSlave.hrFmtCombo,
                              XSignal(XComboBox_activated_signal),
                              mb_slaveHrFmtSlot);
            XWidget_show((XWidget*)s_mbSlave.hrFmtCombo);
            XBoxLayout_addWidget(&s_mbSlave.layHrTitle,
                                 (XWidget*)s_mbSlave.hrFmtCombo);
        }
        s_mbSlave.hrHex = 0;
        mb_rowPack(&s_mbSlave.layHrTitle);
        mb_slaveBuildRegTable(s_mbSlave.dataArea, &s_mbSlave.hrTable,
                              s_mbSlave.hrCount, s_mbSlave.root,
                              s_mbSlave.hrHex, mb_slaveHrCellChanged, 1);
        if (s_mbSlave.hrTable)
            XBoxLayout_addWidget(&s_mbSlave.layData,
                                 (XWidget*)s_mbSlave.hrTable);
        /* [2026-10-28 纵向布局收口] 数据区内部同样尾部收 stretch：行数
         * 再少，八条目恒从上往下堆叠，余白留数据区底部（不均摊）。 */
        XBoxLayout_addStretch(&s_mbSlave.layData, 1);
    }

    /* [2026-10-28 纵向布局收口] 同主站页：尾部收 stretch，行数再少内容
     * 也恒从上往下堆叠，余白全留底部（不均摊到上部各行）。 */
    XBoxLayout_addStretch(&s_mbSlave.layRoot, 1);
    /* 装配收口：内容根挂布局器；scroll 装内容件并定滚动纪律（水平条
     * AlwaysOff，竖条默认 AsNeeded=全页唯一滚动条）。此后堆叠布局重贴
     * scroll 几何即经框架 widgetResizable 重排版→内容根
     * resize→activate 自动重排 + 重解算档位。 */
    XWidget_setLayout(s_mbSlave.pageRoot, (XLayout*)&s_mbSlave.layRoot);
    XAbstractScrollArea_setHorizontalScrollBarPolicy(
        (XAbstractScrollArea*)s_mbSlave.scroll, XScrollBarPolicy_AlwaysOff);
    XScrollArea_setWidget(s_mbSlave.scroll, s_mbSlave.root); /* 收编内容件。 */
    /* 常驻 server：建好即挂 map/接信号/刷参数 ⇒ 启动前就能单机点灯、
     * 改寄存器（写路径不依赖连接态）。 */
    mb_slaveEnsureServer();
    /* [死链巡检下沉 2026-10-29] CLOSE-WAIT/半开死链巡检已收编框架：
     * XModbusTcpServer 内置 1s 巡检定时器（open 启动/close 停止），本页
     * 不再自挂 reapTimer。 */
    /* 尾拍含整页竖滚首拍（syncViewport 收口调 fitScrollContent；视口
     * 未就位时自退避，show/resize 路径再收敛）。 */
    mb_slaveSyncViewport();

    /* [串口从站联调 2026-10-28] env XGUI_DEMO_MB_SLAVE_SERIAL=<端口名>：
     * 从站页切到串口 RTU 通道并锁定端口（485 联调：板子开从站）。
     * env XGUI_DEMO_MB_SLAVE_BAUD=<波特率>：指定波特率（缺省沿用下拉
     * 首项=9600）。二者必须早于 AUTOSTART=slave——启动读的是当下通道与
     * 端口下拉值。 */
    {
        char slaveSerialEnv[64];
        char slaveBaudEnv[32];
        mb_envCopy(slaveSerialEnv, sizeof(slaveSerialEnv),
                   "XGUI_DEMO_MB_SLAVE_SERIAL");
        mb_envCopy(slaveBaudEnv, sizeof(slaveBaudEnv),
                   "XGUI_DEMO_MB_SLAVE_BAUD");
        if (slaveSerialEnv[0]) {
            if (slaveBaudEnv[0] && s_mbSlave.serialBaudCombo) {
                /* 波特率下拉按文本匹配（"9600"/"19200"/…），找不到就补一条。 */
                int b = atoi(slaveBaudEnv);
                if (b > 0) {
                    char buf[16];
                    int idx = -1;
                    int i;
                    int n = XComboBox_count(s_mbSlave.serialBaudCombo);
                    snprintf(buf, sizeof(buf), "%d", b);
                    for (i = 0; i < n; ++i) {
                        const char* item =
                            XComboBox_itemText_2(s_mbSlave.serialBaudCombo, i);
                        if (item && strcmp(item, buf) == 0) { idx = i; break; }
                    }
                    if (idx < 0) {
                        XComboBox_addItem_2(s_mbSlave.serialBaudCombo, buf);
                        idx = XComboBox_count(s_mbSlave.serialBaudCombo) - 1;
                    }
                    XComboBox_setCurrentIndex(s_mbSlave.serialBaudCombo, idx);
                }
            }
            if (s_mbSlave.serialNameCombo)
                mb_serialComboSelect(s_mbSlave.serialNameCombo,
                                     slaveSerialEnv);
            if (s_mbSlave.channelCombo) {
                XComboBox_setCurrentIndex(s_mbSlave.channelCombo, 1);
                mb_slaveOnChannelChanged(NULL, NULL);
            }
            XPrintf("XGuiWindowDemo: mbSlave channel=RTU serial=%s baud=%s\n",
                    s_mbSlave.serialNameCombo
                        ? XComboBox_currentText_2(s_mbSlave.serialNameCombo)
                        : "(none)",
                    s_mbSlave.serialBaudCombo
                        ? XComboBox_currentText_2(s_mbSlave.serialBaudCombo)
                        : "(none)");
        }
    }
    /* [端到端联调入口] env XGUI_DEMO_MB_AUTOSTART=slave：构建后程序化
     * 启动监听（XAbstractButton_click 走完整激活流程；回环联调用）。 */
    {
        char autoRole[32];
        mb_envCopy(autoRole, sizeof(autoRole), "XGUI_DEMO_MB_AUTOSTART");
        if (autoRole[0] && strcmp(autoRole, "slave") == 0 && s_mbSlave.startBtn) {
            XAbstractButton_click((XAbstractButton*)s_mbSlave.startBtn);
            XPrintf("XGuiWindowDemo: modbus autostart slave done\n");
        }
    }
    /* [10-18 二次追加] 页堆叠挂 scroll（整页竖滚区），内容件=内容根。 */
    return (XWidget*)s_mbSlave.scroll;
}

int demo_page_modbus_slave_autotest(XWidget* page)
{
    if (!page) return -1;
    {
        int failures = 0;
        if (!s_mbSlave.channelCombo || !s_mbSlave.startBtn)
            ++failures;
        /* [常驻 2026-10-18] 原 `if (s_mbSlave.server) ++failures;` 已不
         * 成立：build 末尾 ensureServer，server != NULL 是**期望**状态，
         * 须改验 listening（构建后未监听）。 */
        if (s_mbSlave.listening) ++failures;
        /* [布局容器化 2026-10-17] 同主站页：断言 isVisible+尺寸>0+父子
         * 关系（原坐标相交断言随布局容器化移除）。
         * [10-18 二次追加] page 入参=整页竖滚区（scroll），行内控件的
         * 父级是内容根 s_mbSlave.root（scroll 内容件）。 */
        if (!s_mbSlave.tcpLbl ||
            !XWidget_isVisible((XWidget*)s_mbSlave.tcpLbl))
            ++failures;
        if (!s_mbSlave.tcpPortEdit ||
            XWidget_width((XWidget*)s_mbSlave.tcpPortEdit) <= 0 ||
            XWidget_height((XWidget*)s_mbSlave.tcpPortEdit) <= 0 ||
            XWidget_parentWidget((XWidget*)s_mbSlave.tcpPortEdit) !=
                s_mbSlave.root)
            ++failures;
        /* ---- 四区存在（滚动壳 diScroll/doScroll 随 10-18 二次追加删除，
         *         字段已不存在——编译期锁死不复生）---- */
        if (!s_mbSlave.diGridHost || !s_mbSlave.doGridHost ||
            !s_mbSlave.irTable || !s_mbSlave.hrTable) ++failures;
        /* ---- 挂载链（确定性，与布局度量无关）----
         * [10-18 二次追加·整页竖滚] scroll 内容件=内容根；灯格宿主与
         * 两表直接平铺进 layData，父级= dataArea；参数合并行控件父级=
         * 内容根；「按点数重建」两枚直挂 dataArea。 */
        if (!s_mbSlave.scroll ||
            XScrollArea_widget(s_mbSlave.scroll) != s_mbSlave.root)
            ++failures;
        if (!s_mbSlave.dataArea ||
            XWidget_parentWidget((XWidget*)s_mbSlave.dataArea) !=
                s_mbSlave.root)
            ++failures;
        if (!s_mbSlave.diGridHost ||
            XWidget_parentWidget((XWidget*)s_mbSlave.diGridHost) !=
                s_mbSlave.dataArea) ++failures;
        if (!s_mbSlave.doGridHost ||
            XWidget_parentWidget((XWidget*)s_mbSlave.doGridHost) !=
                s_mbSlave.dataArea) ++failures;
        if (!s_mbSlave.irTable ||
            XWidget_parentWidget((XWidget*)s_mbSlave.irTable) !=
                s_mbSlave.dataArea) ++failures;
        if (!s_mbSlave.hrTable ||
            XWidget_parentWidget((XWidget*)s_mbSlave.hrTable) !=
                s_mbSlave.dataArea) ++failures;
        if (!s_mbSlave.inCountSpin ||
            XWidget_parentWidget((XWidget*)s_mbSlave.inCountSpin) !=
                s_mbSlave.dataArea) ++failures;
        if (!s_mbSlave.outCountSpin ||
            XWidget_parentWidget((XWidget*)s_mbSlave.outCountSpin) !=
                s_mbSlave.dataArea) ++failures;
        if (!s_mbSlave.applyDiBtn || !s_mbSlave.applyDoBtn ||
            XWidget_parentWidget((XWidget*)s_mbSlave.applyDiBtn) !=
                s_mbSlave.dataArea ||
            XWidget_parentWidget((XWidget*)s_mbSlave.applyDoBtn) !=
                s_mbSlave.dataArea) ++failures;
        if (!s_mbSlave.diAllOnBtn || !s_mbSlave.diAllOffBtn ||
            !s_mbSlave.allOnBtn || !s_mbSlave.allOffBtn) ++failures;
        /* ---- 滚动条纪律（[10-18 二次追加] 全页唯一滚动条=scroll 竖条：
         *         水平条必须 AlwaysOff；策略读的是存储值，与布局无关）---- */
        if (!s_mbSlave.scroll ||
            XAbstractScrollArea_horizontalScrollBarPolicy(
                (XAbstractScrollArea*)s_mbSlave.scroll) !=
                XScrollBarPolicy_AlwaysOff)
            ++failures;
        /* ---- 新布局视口快照：列数/点数解算已被首拍 syncViewport 落位
         *         （build 末尾必调）---- */
        if (s_mbSlave.gridCols < 1 || s_mbSlave.gridPts < 1) ++failures;
        /* ---- 换行灯格宿主尺寸公式（读 maximumSize：min=max 立即写入，
         *         与布局是否激活无关）----
         * [10-18 二次追加] 宽=列数×单元宽、高=ceil(点数/列数)×单元高
         * （放不下换行往下放一行，无滚动壳）。 */
        if (s_mbSlave.diGridHost && s_mbSlave.doGridHost) {
            int cols = s_mbSlave.gridCols > 0 ? s_mbSlave.gridCols : 1;
            /* [竖屏适配 2026-10-25] 纵距与重建同源（档位函数），宽档
             * 仍等于 MB_CELL_H，桌面断言口径不变。 */
            int pitch = mb_cellPitchH(s_mbSlave.compact);
            int diRows = (s_mbSlave.inCount + cols - 1) / cols;
            int doRows = (s_mbSlave.outCount + cols - 1) / cols;
            if (diRows < 1) diRows = 1;
            if (doRows < 1) doRows = 1;
            if (XWidget_maximumSize((XWidget*)s_mbSlave.diGridHost).width !=
                    cols * MB_CELL_W ||
                XWidget_maximumSize((XWidget*)s_mbSlave.diGridHost).height !=
                    diRows * pitch)
                ++failures;
            if (XWidget_maximumSize((XWidget*)s_mbSlave.doGridHost).width !=
                    cols * MB_CELL_W ||
                XWidget_maximumSize((XWidget*)s_mbSlave.doGridHost).height !=
                    doRows * pitch)
                ++failures;
        } else {
            ++failures;
        }
        /* ---- 两表确已装配（rowCount/columnCount 判别力强且与布局度量
         *         无关；表本身不带定宽，故不读 maximumSize）
         * [10-18 三次追加] 行数断言改对 irCount/hrCount 副本（默认 16，
         * SpinBox 1..256 可调）。---- */
        if (s_mbSlave.irTable &&
            XTableWidget_rowCount(s_mbSlave.irTable) != s_mbSlave.irCount)
            ++failures;
        if (s_mbSlave.irTable && XTableWidget_columnCount(s_mbSlave.irTable) != 2)
            ++failures;
        if (s_mbSlave.hrTable &&
            XTableWidget_rowCount(s_mbSlave.hrTable) != s_mbSlave.hrCount)
            ++failures;
        if (s_mbSlave.hrTable && XTableWidget_columnCount(s_mbSlave.hrTable) != 2)
            ++failures;
        if (s_mbSlave.irTable == s_mbSlave.hrTable) ++failures; /* 两表独立 */
        /* ---- [10-18 三次追加] 段标题行：标签+数量 SpinBox 就位、范围
         *         1..256、默认 16；四段纵向次序不倒（DI/DO 宿主 → IR 标题
         *         → IR 表 → HR 标题 → HR 表；同在 dataArea 坐标系可直接
         *         比 y——兼锁旧「标题与表对调」缺陷不复生）。---- */
        if (!s_mbSlave.irTitleLbl || !s_mbSlave.hrTitleLbl ||
            !s_mbSlave.irCountSpin || !s_mbSlave.hrCountSpin)
            ++failures;
        if (s_mbSlave.irTitleLbl &&
            XWidget_parentWidget((XWidget*)s_mbSlave.irTitleLbl) !=
                s_mbSlave.dataArea) ++failures;
        if (s_mbSlave.hrTitleLbl &&
            XWidget_parentWidget((XWidget*)s_mbSlave.hrTitleLbl) !=
                s_mbSlave.dataArea) ++failures;
        if (s_mbSlave.irCountSpin &&
            XWidget_parentWidget((XWidget*)s_mbSlave.irCountSpin) !=
                s_mbSlave.dataArea) ++failures;
        if (s_mbSlave.hrCountSpin &&
            XWidget_parentWidget((XWidget*)s_mbSlave.hrCountSpin) !=
                s_mbSlave.dataArea) ++failures;
        /* [2026-10-29 断言对齐] min 期望 0：ff5f39f3「数量可归零」把
         * 两表数量 SpinBox min 定为 0（无 IR/HR 区远程 IO 允许配 0），
         * 本页断言未随改导致页 18 自检恒挂——按提交意图对齐。 */
        if (s_mbSlave.irCountSpin &&
            (XSpinBox_minimum(s_mbSlave.irCountSpin) != 0 ||
             XSpinBox_maximum(s_mbSlave.irCountSpin) !=
                 MB_SLAVE_REG_MAX_ROWS ||
             XSpinBox_value(s_mbSlave.irCountSpin) != MB_SLAVE_REG_ROWS))
            ++failures;
        if (s_mbSlave.hrCountSpin &&
            (XSpinBox_minimum(s_mbSlave.hrCountSpin) != 0 ||
             XSpinBox_maximum(s_mbSlave.hrCountSpin) !=
                 MB_SLAVE_REG_MAX_ROWS ||
             XSpinBox_value(s_mbSlave.hrCountSpin) != MB_SLAVE_REG_ROWS))
            ++failures;
        if (s_mbSlave.doGridHost && s_mbSlave.irTitleLbl &&
            s_mbSlave.irTable && s_mbSlave.hrTitleLbl && s_mbSlave.hrTable) {
            int yDo = XWidget_y((XWidget*)s_mbSlave.doGridHost);
            int yIrT = XWidget_y((XWidget*)s_mbSlave.irTitleLbl);
            int yIr = XWidget_y((XWidget*)s_mbSlave.irTable);
            int yHrT = XWidget_y((XWidget*)s_mbSlave.hrTitleLbl);
            int yHr = XWidget_y((XWidget*)s_mbSlave.hrTable);
            if (!(yDo < yIrT && yIrT < yIr && yIr < yHrT && yHrT < yHr))
                ++failures;
        } else {
            ++failures;
        }
        /* ---- 表满高全展开 + 列宽铺满表宽（[10-18 二次追加·滚动条纪律]）----
         * 高 = 表头高 + 当前行数×统一行高（[10-18 三次追加] 行数=副本，
         * 垂直超出由整页竖滚承担）；地址:值 两列宽合计 = 表宽 - 行号列
         * （表内无横滚条空间）。 */
        {
            XTableWidget* tabs[2];
            int ti;
            tabs[0] = s_mbSlave.irTable;
            tabs[1] = s_mbSlave.hrTable;
            for (ti = 0; ti < 2; ++ti) {
                XTableWidget* tbl = tabs[ti];
                XSize mx;
                int fullH;
                int bodyW;
                int colSum;
                int rows;
                if (!tbl) { ++failures; continue; }
                rows = XTableWidget_rowCount(tbl);
                mx = XWidget_maximumSize((XWidget*)tbl);
                fullH = (int)tbl->m_headerHeight +
                        XTableView_rowHeight(&tbl->m_base, 0) * rows;
                if (mx.height != fullH || mx.width < MB_REG_MIN_COL_W)
                    ++failures;
                bodyW = mx.width -
                        XTableView_verticalHeaderWidth(&tbl->m_base);
                colSum = XTableView_columnWidth(&tbl->m_base, 0) +
                         XTableView_columnWidth(&tbl->m_base, 1);
                if (bodyW > 0 && colSum != bodyW) ++failures;
            }
        }
        /* ---- [10-19 框架编辑器迁移] 两表编辑门禁已开且值格无常驻框 ----
         * 观察态纯文本（用户反馈的核心观感）；编辑门禁=表级
         * setItemsEditable(true)，IR/HR 各自独立。 */
        if (!s_mbSlave.irTable || !s_mbSlave.hrTable ||
            !XAbstractItemView_itemsEditable(&s_mbSlave.irTable->m_base.m_base) ||
            !XAbstractItemView_itemsEditable(&s_mbSlave.hrTable->m_base.m_base))
            ++failures;
        if (XTableWidget_cellWidget(s_mbSlave.irTable, 0, 1) ||
            XTableWidget_cellWidget(s_mbSlave.hrTable, 0, 1))
            ++failures;
        /* [10-19 对齐 Qt item flags] 地址列只读：edit() 门禁直接拒绝；
         * 值列照常可编辑。 */
        if (XAbstractItemView_edit(&s_mbSlave.irTable->m_base.m_base,
                                   0, 0) ||
            XAbstractItemView_edit(&s_mbSlave.hrTable->m_base.m_base,
                                   0, 0))
            ++failures;
        if (!XAbstractItemView_edit(&s_mbSlave.irTable->m_base.m_base,
                                    0, 1))
            ++failures;
        XAbstractItemView_closeEditor(
            &s_mbSlave.irTable->m_base.m_base,
            s_mbSlave.irTable->m_base.m_base.m_editor,
            XItemDelegateEndEditHint_NoHint);
        /* ---- [10-19 框架编辑器迁移] 编辑器开合/提交端到端回归锁 ----
         * 程序化 edit() 开 IR[2] 编辑器 → 改文本 → 直发 Return（编辑器
         * 键盘拦截→委托 commitData/closeEditor 链）→ 断言会话关闭+
         * 数据区落库+单元格文本同步。 */
        {
            XAbstractItemView* iv = &s_mbSlave.irTable->m_base.m_base;
            uint16_t savedProbe = 0;
            uint16_t nowProbe = 0;
            XModbusServer_data2(s_mbSlave.server, XModbusInputRegisters,
                                2, &savedProbe);
            if (XAbstractItemView_edit(iv, 2, 1) && iv->m_editor) {
                XKeyEvent* ke = XKeyEvent_create_ex(
                    XCLASS_DEFAULT_MEMORY_TYPE, XEVENT_TYPE_KEY_PRESS,
                    (int)XKey_Return, 0);
                XLineEdit_setText((XLineEdit*)iv->m_editor, "555");
                if (ke) {
                    XObject_event_base((XObject*)iv->m_editor,
                                       (XEvent*)ke);
                    XClassDelete((XEvent*)ke);
                }
                if (XAbstractItemView_isEditing(iv)) ++failures;
                if (!XModbusServer_data2(s_mbSlave.server,
                                         XModbusInputRegisters, 2,
                                         &nowProbe) || nowProbe != 555)
                    ++failures;
                {
                    const char* cellText =
                        xTwTextUtf8(s_mbSlave.irTable, 2, 1);
                    if (!cellText || strcmp(cellText, "555") != 0)
                        ++failures;
                }
                /* 还原。 */
                XModbusServer_setData2(s_mbSlave.server,
                                       XModbusInputRegisters, 2,
                                       savedProbe);
                xTwSetTextUtf8(s_mbSlave.irTable, 2, 1, "0");
            } else {
                ++failures;
            }
        }
        /* ---- 灯格按点数建成（默认 8 点）---- */
        if (s_mbSlave.inCount > 0 && !s_mbSlave.diCells[0]) ++failures;
        if (s_mbSlave.outCount > 0 && !s_mbSlave.doCells[0]) ++failures;
        /* ---- 单机可调前提：数据宿主就绪但未监听 ---- */
        if (!s_mbSlave.server) ++failures;
        /* ---- [CLOSE-WAIT 根修 2026-10-19] 死链巡检定时器已挂（页根
         *         子对象；回调自守卫，非 TCP 通道空转）---- */
#if !defined(_WIN32) && XMODBUS_TCP_ON
        /* [死链巡检下沉 2026-10-29] 机制已收编框架：对 TCP 服务器手动
         * 触发一轮框架 sweep 验证公开 API 链路（表空零开销，幂等安全）。 */
        if (s_mbSlave.server && s_mbSlave.channelCombo &&
            XComboBox_currentIndex(s_mbSlave.channelCombo) == 0)
            XModbusTcpServer_sweepDeadClients(
                (XModbusTcpServer*)s_mbSlave.server);
        else
            ++failures;
#endif
        /* ---- [读事件计数 2026-10-30] 页内真 server 的读事件链路自检 ----
         * 用页内**真 server 对象**走一次网络读请求（processRequest =
         * TCP/RTU 服务端处理请求的同一入口），断言三件事：
         *   ① 读事件计数 +1（框架 dataRead 信号 → 页内槽）；
         *   ② 计数标签文本含「读事件: N」（写/读两计数并排在一枚标签里）；
         *   ③ 本地读（data2）**不**加计数（回显自读不造幽灵计数）。
         * 计数器为页内状态，断言前先记基线（自检可能重入）。 */
        if (s_mbSlave.server && s_mbSlave.statLabel) {
            unsigned baseRead = s_mbSlave.readEvents;
            unsigned baseWrite = s_mbSlave.writeEvents;
            uint8_t reqData[4];
            XModbusRequest* req = NULL;
            XModbusResponse* resp = NULL;
            reqData[0] = 0; reqData[1] = 0;   /* 起始地址 0 */
            reqData[2] = 0; reqData[3] = 1;   /* 数量 1 */
            req = XModbusRequest_create_with_code(XModbusPdu_ReadHoldingRegisters);
            if (req) {
                XModbusPdu_setData((XModbusPdu*)req, reqData, 4);
                resp = XModbusServer_processRequest_base(s_mbSlave.server, req);
                if (!resp || XModbusPdu_isException((XModbusPdu*)resp))
                    ++failures;
                if (resp) XClassDelete(resp);
                XClassDelete(req);
            } else {
                ++failures;
            }
            if (s_mbSlave.readEvents != baseRead + 1) ++failures;
            if (s_mbSlave.writeEvents != baseWrite) ++failures; /* 读不增写计数 */
            {
                const char* txt = s_mbSlave.statLabel
                    ? XString_toUtf8(XLabel_text(s_mbSlave.statLabel)) : NULL;
                char want[64];
                snprintf(want, sizeof(want),
                         "\xE8\xAF\xBB\xE4\xBA\x8B\xE4\xBB\xB6: %u",
                         s_mbSlave.readEvents); /* 读事件: N */
                if (!txt || !strstr(txt, want)) ++failures;
                /* 写事件计数文本（与读事件并排在一枚标签里）。 */
                if (!txt || !strstr(txt,
                        "\xE5\x86\x99\xE4\xBA\x8B\xE4\xBB\xB6")) ++failures;
            }
            /* 本地读不得加计数。 */
            {
                uint16_t v = 0;
                XModbusServer_data2(s_mbSlave.server,
                                    XModbusHoldingRegisters, 0, &v);
                if (s_mbSlave.readEvents != baseRead + 1) ++failures;
            }
        } else {
            ++failures;
        }
        /* ---- 灯格写路径（评审④ 断点回归锁）----
         * 框架派发槽时给出的 sender 不是发射方（实测是页根），故本页全部
         * 索引槽都按「编译期行号」取参；此处直接调 mb_slaveSetBit 走同一条
         * 写路径，验证「本地点灯 → 数据区」这一段（值进 map 即主站可读）。 */
        if (s_mbSlave.server && s_mbSlave.outCount > 3) {
            uint16_t saved = 0, now = 0;
            if (XModbusServer_data2(s_mbSlave.server, XModbusCoils, 3, &saved)) {
                mb_slaveSetBit(XModbusCoils, 3, true);
                if (!XModbusServer_data2(s_mbSlave.server, XModbusCoils, 3,
                                         &now) || now != 1)
                    ++failures;
                /* [10-18 用户追加规格⑤ 保值回归锁] 点「按点数重建(输出)」
                 * （编译期槽直调，走与按钮同一写路径）后值必须保留——
                 * mb_slaveRebuildMap 的 setValueCount 保值语义不允许被
                 * 新布局破坏；随后换行行数按新点数重算。 */
                s_mbSlave.outCountSpin
                    ? XSpinBox_setValue(s_mbSlave.outCountSpin, 10) : 0;
                mb_slaveApplyDoSlot(NULL, NULL);
                if (!XModbusServer_data2(s_mbSlave.server, XModbusCoils, 3,
                                         &now) || now != 1)
                    ++failures;
                {
                    int cols = s_mbSlave.gridCols > 0 ? s_mbSlave.gridCols : 1;
                    int pitch = mb_cellPitchH(s_mbSlave.compact);
                    int doRows = (s_mbSlave.outCount + cols - 1) / cols;
                    if (doRows < 1) doRows = 1;
                    if (!s_mbSlave.doGridHost ||
                        XWidget_maximumSize((XWidget*)s_mbSlave.doGridHost)
                                .height != doRows * pitch)
                        ++failures;
                }
                mb_slaveSetBit(XModbusCoils, 3, saved != 0);
                /* 还原点数：经段②槽走同一重建路径（幂等）。 */
                s_mbSlave.outCountSpin
                    ? XSpinBox_setValue(s_mbSlave.outCountSpin, 8) : 0;
                mb_slaveApplyDoSlot(NULL, NULL);
            } else {
                ++failures;
            }
        }
        /* ---- 本地写入通路（端到端断点回归锁，[10-19 框架编辑器迁移]）----
         * 覆盖「提交文本 → cellChanged 桥 → 寄存器堆」这段：setText 驱动
         * （与编辑器回车提交同一条模型落库链：setItemText→模型 setData→
         * dataChanged 桥→cellChanged 槽）→ data2 读回断言。IR/HR 各验
         * 一次，同时锁死两表桥接槽「表与行号」不串（HR 写不动 IR 区，
         * 反之亦然）。不依赖编辑器焦点/回车投递。 */
        if (s_mbSlave.server && s_mbSlave.irTable && s_mbSlave.hrTable) {
            int k;
            XTableWidget* tabs[2] = { s_mbSlave.irTable, s_mbSlave.hrTable };
            XModbusRegisterType types[2] = { XModbusInputRegisters,
                                             XModbusHoldingRegisters };
            for (k = 0; k < 2; ++k) {
                uint16_t saved = 0;
                uint16_t now = 0;
                uint16_t other = 0;
                char back[8];
                if (!XModbusServer_data2(s_mbSlave.server, types[k],
                                         3, &saved)) {
                    ++failures;
                    continue;
                }
                xTwSetTextUtf8(tabs[k], 3, 1, "1234");
                if (!XModbusServer_data2(s_mbSlave.server, types[k],
                                         3, &now) || now != 1234)
                    ++failures;
                /* 串槽检查：本表提交不得写到另一张表的寄存器区。 */
                if (XModbusServer_data2(s_mbSlave.server, types[1 - k],
                                        3, &other) && other == 1234 &&
                    saved != 1234)
                    ++failures;
                /* 还原：setData2 落库 + setText 同步文本（槽差量早退）。 */
                XModbusServer_setData2(s_mbSlave.server, types[k], 3, saved);
                snprintf(back, sizeof(back), "%u", (unsigned)saved);
                xTwSetTextUtf8(tabs[k], 3, 1, back);
            }
        }
        /* ---- [10-19 框架编辑器迁移] 观察态无框；编辑器几何/可见性/生命
         * 周期由框架视图管理，原「逐框审计/摆位跟随」机制随常驻框退役，
         * 无对应断言（编辑器开合走 XAbstractItemView_edit 框架路径）。 */
        /* ---- [10-18 三次追加] 数量扩缩容 + 保值 + 表内滚动回归 ----
         * IR[2]=4321（setText 驱动，与编辑提交同链）→ 扩到 64 行：
         * rowCount 同步、值不丢、新行回显 map 值；扩容后表满高 > 视口
         * ⇒ 竖滚条有行程，滚动条置中/复原（框架 scrollContentsBy 路径）；
         * 收缩回 16：值仍在 map。最后还原 IR[2]。 */
        if (s_mbSlave.server && s_mbSlave.irCountSpin && s_mbSlave.irTable) {
            uint16_t savedIr2 = 0;
            XScrollBar* vsb;
            if (!XModbusServer_data2(s_mbSlave.server,
                                     XModbusInputRegisters, 2, &savedIr2)) {
                ++failures;
                savedIr2 = 0;
            }
            xTwSetTextUtf8(s_mbSlave.irTable, 2, 1, "4321");
            XSpinBox_setValue(s_mbSlave.irCountSpin, 64);
            mb_slaveApplyRegCounts(); /* 与 valueChanged 槽同一路径，幂等。 */
            {
                uint16_t now = 0;
                const char* newCell;
                if (XTableWidget_rowCount(s_mbSlave.irTable) != 64 ||
                    !XModbusServer_data2(s_mbSlave.server,
                                         XModbusInputRegisters, 2, &now) ||
                    now != 4321)
                    ++failures;
                /* 新行（63）回显 map 值（未写过 ⇒ "0"）——「已填值不丢」
                 * 与新行初始化的闭环。 */
                newCell = xTwTextUtf8(s_mbSlave.irTable, 63, 1);
                if (!newCell || strcmp(newCell, "0") != 0)
                    ++failures;
            }
            vsb = XAbstractScrollArea_verticalScrollBar(
                      (XAbstractScrollArea*)s_mbSlave.irTable);
            if (vsb && XScrollBar_maximum(vsb) > 0) {
                XScrollBar_setValue(vsb, XScrollBar_maximum(vsb) / 2);
                XScrollBar_setValue(vsb, 0);
            }
            XSpinBox_setValue(s_mbSlave.irCountSpin, MB_SLAVE_REG_ROWS);
            mb_slaveApplyRegCounts();
            {
                uint16_t now = 0;
                if (XTableWidget_rowCount(s_mbSlave.irTable) !=
                        MB_SLAVE_REG_ROWS ||
                    !XModbusServer_data2(s_mbSlave.server,
                                         XModbusInputRegisters, 2, &now) ||
                    now != 4321)
                    ++failures;
            }
            /* 还原 IR[2] 原值与单元格文本。 */
            XModbusServer_setData2(s_mbSlave.server, XModbusInputRegisters,
                                   2, savedIr2);
            {
                char back[8];
                snprintf(back, sizeof(back), "%u", (unsigned)savedIr2);
                xTwSetTextUtf8(s_mbSlave.irTable, 2, 1, back);
            }
        }
        return failures;
    }
}

/** @brief 从站页自适应重排（xgui_demo_pages.h 契约）：转发视口解算。
 *  @details [四区同屏 2026-10-18] 档位判定改由 mb_slaveSyncViewport 统一
 *          承担（build 末尾 / 页根 resizeEvent / 本函数三入口，幂等）。
 *          旧版「定宽 622/定高 330」硬口径随 dataTable 删除作废。 */
void demo_page_modbus_slave_adapt(XWidget* page)
{
    (void)page;
    mb_slaveSyncViewport();
}

/** @brief 主站页自适应重排（xgui_demo_pages.h 契约）。
 * @details [布局容器化 2026-10-17] 页内几何分配全权移交页根 XBoxLayout
 *          （build 一次装配）——XStackedLayout 重贴根几何时经
 *          resize→XLayout_activate 自动重排，寄存器表列组/显示行随视
 *          口的自适应由页根 resizeEvent（MbMasterRoot）承接。
 *          [竖屏适配 2026-10-25] 宽度分档入口：走 regSync 同一条收敛
 *          链（紧凑档翻单列+触控行高先行，表几何随后跟随），幂等。 */
void demo_page_modbus_master_adapt(XWidget* page)
{
    (void)page;
    mb_masterRegSyncViewport();
}

#else /* !MB_PAGE_ENABLED */

/* 契约桩：模块被裁剪时主文件可无条件链接。 */
XWidget* demo_page_modbus_master_build(XWidget* parent,
                                       DemoPageStatusFn statusFn, void* user)
{
    (void)parent; (void)statusFn; (void)user;
    return (XWidget*)0;
}

XWidget* demo_page_modbus_slave_build(XWidget* parent,
                                      DemoPageStatusFn statusFn, void* user)
{
    (void)parent; (void)statusFn; (void)user;
    return (XWidget*)0;
}

int demo_page_modbus_master_autotest(XWidget* page)
{
    (void)page;
    return -1;
}

int demo_page_modbus_slave_autotest(XWidget* page)
{
    (void)page;
    return -1;
}

void demo_page_modbus_master_adapt(XWidget* page)
{
    (void)page;
}

void demo_page_modbus_slave_adapt(XWidget* page)
{
    (void)page;
}

#endif /* MB_PAGE_ENABLED */
