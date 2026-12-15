#ifndef XIOTEST_H
#define XIOTEST_H
#ifdef __cplusplus
extern "C" {
#endif
#include"CXinYueConfig.h"
#include "XTestMenu.h"
#include"XClass.h"
/* [2026-12-08 补·门禁缺口 OLD-RED] `bool` 的声明不保证随上面的头间接引入
   （XClass.h/CXinYueConfig.h 均不 include stdbool.h），本头下方新增的
   XFileTest_runAll 及其它 runAll 声明都用 bool => 显式引入，避免
   依赖包含顺序（MSVC 下缺声明会是 C2065/C2196）。 */
#include <stdbool.h>
#if DEMOTEST_ON
	void XTestMenu_XIOTest(XTestMenu* root);
	void XTestMenu_XSerialPortTest(XTestMenu* root);
	void XTestMenu_XSocketTest(XTestMenu* root);
	void XTestMenu_XSslTest(XTestMenu* root);
	void XTestMenu_XUdpSocketTest(XTestMenu* root);

	/* UDP 定向收发与源地址校验回归（命令行 --test udp-directed）：
	   针对 Linux io_uring 驱动 UDP 目的地址丢失 / connect 未落实 /
	   取源地址返回垃圾数据三处缺陷建立的红线测试。 */
	int  XUdpDirectedTest_run(void);
	void XUdpDirectedTest(void);
	/* UDP bindAny 地址族选择 / IPv4-only 回退回归（--test udp-bind-family）：
	   双栈优先保持 + XNET_DISABLE_IPV6=1 强制回退 IPv4-Any，并验证回退
	   后的套接字可真实收发。返回失败用例数（0=全通过）。 */
	int  XUdpBindFamilyTest_run(void);
	void XUdpBindFamilyTest(void);
	void XTestMenu_XTcpSocketTest(XTestMenu* root);
	void XTestMenu_XTcpServerTest(XTestMenu* root);

	/* XTcpServer 命令行自动回归（--test xtcpserver）：进程内自跑全部用例，
	   返回 0 表示全通过。供 CI/联调脚本化验证。 */
	int  XTcpServerTest_run(void);

	/* 套接字「读挂起后不再收数据」专项回归（--test xsocket-stall）：
	   长空闲/高频/背压/双向/重连/串包六组，返回失败数（0=全通过）。 */
	int  XSocketStallTest_run(void);
	/* 命名管道（Windows 本地流）专项回归（--test xsocket-pipe）：
	   连通+双向收发/对端关管/大块不截断三组，返回失败数（0=全通过）。
	   管道走 CreateFileA+同步 ReadFile/WriteFile，**不走**套接字的
	   WSAEventSelect 路径 ⇒ 套接字回归一条都覆盖不到它，故另立门户。 */
	int  XSocketPipeTest_run(void);
	void XTestMenu_XHostInfoTest(XTestMenu* root);
	void XTestMenu_XDirTest(XTestMenu* root);
	void XTestMenu_XFileTest(XTestMenu* root);

	/* XFile 完整 API 自动化回归（--test xfile）。
	   [2026-12-08 补·门禁缺口 OLD-RED] 此前 XFileTest 唯一的接线是交互菜单
	   （XFileTest.c 的 XTestMenu_XFileTest -> XTestMenu_setActionFunction），
	   `--test xdevice-file`（main.c -> XDeviceFileTest_runAll，平台 API 口径）
	   与 `--test xconsole-shell` 均不会执行它 => XFile 测试文件里的断言
	   （含 test_channels 的通道数断言，见 XFileTest.c test_channels）在
	   全仓没有任何自动化调用点，改坏了也不会红。本入口把同一份用例接到
	   命名测试链上，返回 true 表示全部检查通过。 */
	bool XFileTest_runAll(void);

	void XTestMenu_XFileInfoTest(XTestMenu* root);
	void XTestMenu_XSaveFileTest(XTestMenu* root);
	void XTestMenu_XFileDescriptorTest(XTestMenu* root);
	void XPWMDeviceTest();
#endif // DEMOTEST_ON
	/* 百度外网测试（lwIP DNS + TCP80 + HTTP GET；--test xsocket-baidu 派发）。
	 * 无条件声明：main.c 的命名入口在 DEMOTEST_ON 外也要可见。 */
	void XSocketTest_Baidu(void);
	/* 百度 HTTPS 测试（XSslSocket/mbedTLS；--test xsocket-baidu-https 派发）。 */
	void XSocketTest_BaiduHttps(void);

#ifdef __cplusplus
}
#endif	
#endif
