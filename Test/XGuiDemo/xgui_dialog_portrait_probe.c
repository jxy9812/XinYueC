/**
 * @file       xgui_dialog_portrait_probe.c
 * @brief      对话框族竖屏适配探针（无主窗、纯对话框序列、文件驱动相位）。
 * @details    [2026-10-26 对话框竖屏适配战役] 在竖屏 Xvfb（如 480x800）下
 *             逐个打开 xguidemo 对话框族的代表对话框，供外部 xwd 截图目验：
 *               0 文件打开对话框   1 文件另存为      2 目录选择对话框
 *               3 输入对话框       4 颜色对话框      5 进度对话框
 *               6 消息框           7 退出
 *             协议：探针起定时器轮询控制文件 /tmp/xfdlg/go——驱动每截完一帧
 *             touch 一次 go，探针关闭当前对话框、打开下一个并打
 *             "READY <name>"；驱动等 READY 行再截下一帧。
 *             文件打开/另存为/目录三相结合非阻塞实例路径
 *             （XFileDialog_open_2 + XGuiApplication_exec，go 驱动收口）；
 *             输入/颜色两相仍走静态便捷函数（阻塞 exec）。
 *             全部对话框无父（顶层窗口），居屏公式走 XDialog 既有漏斗。
 */
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <string.h>

#include "XGuiApplication.h"
#include "XScreen.h"
#include "XTimer.h"
#include "XObject.h"
#include "XDialog.h"
#include "XWindow.h"
#include "XMessageBox.h"
#include "XInputDialog.h"
#include "XFileDialog.h"
#include "XColorDialog.h"
#include "XProgressDialog.h"
#include "XString.h"
#include "XPrintf.h"
#include "XWidget.h"

#define PHASE_COUNT 8

static XWidget* g_mainWin = NULL;   /* 主窗（对话框 parent 语境）。 */
static XWidget* probeMain(void) { return g_mainWin; }
static const char* g_phase = "fileopen";
static int g_go = 0;

static void onQuitTick(void* userData, XTimerData* timer)
{
    (void)userData; (void)timer;
    if (g_go) return;
    {
        FILE* f = fopen("/tmp/xfdlg/go", "rb");
        if (f) { fclose(f); g_go = 1; }
    }
    if (!g_go) return;
    printf("QUIT-ON-GO\n"); fflush(stdout);
    XGuiApplication_quit();
}

/** @brief open_2 完成槽：探针只做截图，选择结果不参与（无副作用）。 */
static void probeFileDoneSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
}

/** @brief 按相位装配文件对话框实例（非阻塞 open_2）。
 *  @details 标题/目录/过滤器与旧静态便捷函数同参：fileopen=打开文件
 *           （ExistingFile，/tmp）、filesave=另存为（AnyFile，/tmp +
 *           预填「未命名.txt」）、dir=选择文件夹（Directory +
 *           ShowDirsOnly，/tmp）。 */
static XFileDialog* probeCreateFileDialog(const char* phase)
{
    XFileDialog* dlg;
    XString* text;
    dlg = XFileDialog_create(probeMain(), 0);
    if (!dlg)
        return NULL;
    if (strcmp(phase, "dir") == 0) {
        XFileDialog_setFileMode(dlg, XFileDialog_Directory);
        XFileDialog_setAcceptMode(dlg, XFileDialog_AcceptOpen);
        XFileDialog_setOption(dlg, XFileDialog_ShowDirsOnly, true);
        text = XString_create_utf8("选择文件夹");
        if (text) {
            XWidget_setWindowTitle((XWidget*)dlg, text);
            XClassDelete((XClass*)text);
        }
        text = XString_create_utf8("/tmp");
        if (text) {
            XFileDialog_setDirectory(dlg, text);
            XClassDelete((XClass*)text);
        }
    } else if (strcmp(phase, "filesave") == 0) {
        XFileDialog_setFileMode(dlg, XFileDialog_AnyFile);
        XFileDialog_setAcceptMode(dlg, XFileDialog_AcceptSave);
        text = XString_create_utf8("文本文件 (*.txt);;所有文件 (*)");
        if (text) {
            XFileDialog_setNameFilter(dlg, text);
            XClassDelete((XClass*)text);
        }
        text = XString_create_utf8("另存为");
        if (text) {
            XWidget_setWindowTitle((XWidget*)dlg, text);
            XClassDelete((XClass*)text);
        }
        text = XString_create_utf8("/tmp");
        if (text) {
            XFileDialog_setDirectory(dlg, text);
            XClassDelete((XClass*)text);
        }
        /* 旧静态入口传 "/tmp/未命名.txt"：拆成父目录 + 预填名。 */
        text = XString_create_utf8("未命名.txt");
        if (text) {
            XFileDialog_selectFile(dlg, text);
            XClassDelete((XClass*)text);
        }
    } else {
        XFileDialog_setFileMode(dlg, XFileDialog_ExistingFile);
        XFileDialog_setAcceptMode(dlg, XFileDialog_AcceptOpen);
        text = XString_create_utf8("文本文件 (*.txt);;所有文件 (*)");
        if (text) {
            XFileDialog_setNameFilter(dlg, text);
            XClassDelete((XClass*)text);
        }
        text = XString_create_utf8("打开文件");
        if (text) {
            XWidget_setWindowTitle((XWidget*)dlg, text);
            XClassDelete((XClass*)text);
        }
        text = XString_create_utf8("/tmp");
        if (text) {
            XFileDialog_setDirectory(dlg, text);
            XClassDelete((XClass*)text);
        }
    }
    return dlg;
}

/* 单相位模式：argv[1]=相位名。go 文件出现即退出（进度/消息框/文件
 * 三族实例 open 相由主循环收口；输入/颜色静态便捷相由 exec 内
 * quitNow 感知收口）。 */
int main(int argc, char* argv[])
{
    XWidget* mainWin;
    XTimer* tick;
    if (argc > 1) g_phase = argv[1];
    if (!XGuiApplication_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, 0, NULL)) {
        printf("probe: app create failed\n");
        return 1;
    }
    mainWin = (XWidget*)XMemory_malloc(sizeof(XWidget), XCLASS_DEFAULT_MEMORY_TYPE);
    if (mainWin) {
        XWidget_init(mainWin, NULL, (XWidgetFlags)XWindowType_Window);
        g_mainWin = mainWin;
        XWidget_resize(mainWin, (argc > 2) ? atoi(argv[2]) : 480,
                       (argc > 3) ? atoi(argv[3]) : 800);
        XWidget_setWindowTitle(mainWin, XString_create_utf8("竖屏对话框探针"));
        XWidget_show(mainWin);
    }
    tick = XTimer_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    XTimer_setInterval(tick, 100);
    XTimer_setTimerCallback(tick, onQuitTick);
    XTimer_start_base(tick);

    if (strcmp(g_phase, "fileopen") == 0 ||
        strcmp(g_phase, "filesave") == 0 ||
        strcmp(g_phase, "dir") == 0) {
        XFileDialog* dlg = probeCreateFileDialog(g_phase);
        if (!dlg) return 2;
        /* 非阻塞实例路径（对标 QFileDialog::open）：go 文件出现由
         * onQuitTick 收口主循环，槽只承接完成信号（无副作用）。 */
        XFileDialog_open_2(dlg, (XObject*)dlg, probeFileDoneSlot, false);
        printf("READY %s\n", g_phase); fflush(stdout);
        XGuiApplication_exec();
    } else if (strcmp(g_phase, "input") == 0) {
        /* 静态便捷路径（实例模式无内容装配）。 */
        XString* r;
        printf("OPEN input\n"); fflush(stdout);
        r = XInputDialog_getText_3(probeMain(), "输入", "请输入名称：",
                                   XLineEditEchoMode_Normal, "默认文本", NULL, NULL);
        printf("DONE input\n"); fflush(stdout);
        if (r) XClassDelete((XClass*)r);
    } else if (strcmp(g_phase, "color") == 0) {
        XColor c;
        XColor_setNamedColor_2(&c, "#336699");
        printf("OPEN color\n"); fflush(stdout);
        c = XColorDialog_getColor_2(c, probeMain(), "设置颜色", 0);
        printf("DONE color\n"); fflush(stdout);
    } else if (strcmp(g_phase, "progress") == 0) {
        XProgressDialog* pd = XProgressDialog_create(probeMain(), 0);
        if (!pd) return 2;
        XProgressDialog_setRange(pd, 0, 100);
        XProgressDialog_setValue(pd, 40);
        XProgressDialog_setLabelText(pd, XString_create_utf8("正在处理，请稍候……"));
        XDialog_open(&pd->m_base);
        printf("READY progress\n"); fflush(stdout);
        XGuiApplication_exec();
    } else if (strcmp(g_phase, "msgbox") == 0) {
        XMessageBox* box = XMessageBox_create(probeMain(), 0);
        if (!box) return 2;
        XMessageBox_setText(box, "竖屏适配目验：这是一个信息消息框。");
        XMessageBox_setIcon(box, XMessageBoxIcon_Information);
        XMessageBox_setStandardButtons(box, (int)XDialogButtonBoxStandard_Ok |
                                            (int)XDialogButtonBoxStandard_Cancel);
        XDialog_open(&box->m_base);
        printf("READY msgbox\n"); fflush(stdout);
        XGuiApplication_exec();
    } else {
        printf("unknown phase %s\n", g_phase);
        return 3;
    }
    return 0;
}
