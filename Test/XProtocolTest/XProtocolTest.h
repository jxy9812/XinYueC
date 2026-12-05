#ifndef XPROTOCOLTEST_H
#define XPROTOCOLTEST_H
#ifdef __cplusplus
extern "C" {
#endif
#include"CXinYueConfig.h"
#include "XTestMenu.h"
#include"XClass.h"
#include "XPlc_config.h"
#if DEMOTEST_ON
	//协议栈
	void XTestMenu_XProtocolTest(XTestMenu* root);
	void XTestMenu_XDataFrameCommTest(XTestMenu* root);
	void XTestMenu_TJCHMICommTest(XTestMenu* root);
	void XTestMenu_XModbusTest(XTestMenu* root);
	void XTestMenu_XMqttTest(XTestMenu* root);
	void XTestMenu_XCanTest(XTestMenu* root);

	//XLink 私有应用层协议（控制进程 <-> GUI 进程 消息互通；实现于 XLinkTest.c）
	void XTestMenu_XLinkTest(XTestMenu* root);

	//XNtp SNTP 客户端（应用内校时；实现于 XNtpTest.c）
	void XTestMenu_XNtpTest(XTestMenu* root);

	//XDdns 动态域名解析客户端（厂商抽象 + 阿里云；实现于 XDdnsTest.c）
	void XTestMenu_XDdnsTest(XTestMenu* root);

	//CANopen 主站协议栈（实现于 XCanOpenTest.c；随 XCAN/XCANOPEN 裁剪联动。
	//须位于本 #if DEMOTEST_ON 外层块内——放外面则 DEMOTEST_ON=0 时声明在
	//实现无 = 链接失败；XS7 先例 :96-111 即嵌于其中）
#if XPROTOCOL_ON && XCAN_ON && XCANOPEN_ON
	void XTestMenu_XCanOpenTest(XTestMenu* root);
	/* 一键入口：CANopen 一期回归全集（--test xcanopen） */
	bool XCanOpenTest_runAll(void);
#endif /* XPROTOCOL_ON && XCAN_ON && XCANOPEN_ON */

	//中盛 CAN IO 模块驱动（实现于 XCanIoModuleTest.c；随 XCAN/设备层裁剪联动。
	//作为 XCan(can) 菜单的子菜单由 XTestMenu_XCanTest 调入）
	void XTestMenu_XCanIoTest(XTestMenu* root);
	/* 一键入口：中盛 IO 模块回归（位图值类型 + loopback 自环；--test xcanio） */
	bool XCanIoModuleTest_runAll(void);

	void XModbusRtuSerialClientTest();
	void XModbusTcpClientTest();
	void XModbusCommEventTest();
	void XModbusAduTest();
	void XModbusPublicApiTest(XVariant* data);
	void XModbusServerCoverageTest(XVariant* data);
	int XModbusCoverageTest_run(void);
	void XDataFrameCommTest();
	void TJCHMICommTest();

	//XModbus 聚合设备闭环 + 485 战役 + XVfd 变频器闭环（2026-10-29 由独立
	//main 可执行收编进主程序：实现于 xmodbus_hub_test.c /
	//xprotocol_campaign_test.c / xfdv_m512_test.c / xfdv_bus485_test.c /
	//xfdv_atv61_test.c；_run 供 --test/Test 命令分派并回失败数，菜单动作
	//签名同 XModbusPublicApiTest。运行前提：驱动脚本先行启动对应虚拟从站）
#if XPROTOCOL_ON && XMODBUS_HUB_ON
	int XModbusHubTest_runEx(int portA, int portB);
	int XModbusHubTest_run(void);
	void XModbusHubTest(XVariant* data);
	int XProtocolCampaignTest_runEx(const char* baseDir, int tcpPort);
	int XProtocolCampaignTest_run(void);
	void XProtocolCampaignTest(XVariant* data);
#endif
#if XPROTOCOL_ON && XMODBUS_CORE_ON
	int XModbusCoreTest_run(void);
#endif
#if XPROTOCOL_ON && XMODBUS_CLIENT_ON
	/* HSF C 端**总回归**（单文件入口）：框架 Modbus 四层根修 + 客户端
	 * 协议契约（历史应答列映射）。见 hsf_regression_test.c 头注。 */
	int HsfRegressionTest_run(void);
	void HsfRegressionTest(XVariant* data);
	/* 历史页「图表缩放取数」专项回归（独立文件）：批次计划（窗内逐行取）/
	 * 可见窗换算（同基准）/ 视口判定 / limit 轮转 / 泄漏自检。
	 * 见 hsf_chart_zoom_test.c 头注。 */
	int HsfChartZoomTest_run(void);
#endif
#if XPROTOCOL_ON && XMODBUS_CLIENT_ON

	/* 虚拟 Modbus 设备（进程内应答，无串口/套接字）：全 C 端离线联调载体。
	 * 验证"设备物理层可替换"——Hub/链路/通道组/设备站一行不改即可跑通。 */
	int XModbusVirtualTest_run(void);
	void XModbusVirtualTest(XVariant* data);
#endif
#if XPROTOCOL_ON && XMODBUS_HUB_ON
	//Hub 从站级通讯约束单测（读帧上限 / 功能码组边界 / 只 FC06）：
	//进程内假从站载体，**不依赖传输层**（实现于 xfdv_hub_limits_test.c）
	int XVfdHubLimitsTest_run(void);
	void XVfdHubLimitsTest(XVariant* data);
#endif
#if XINDUSTRY_ON && XINDUSTRY_CHANNEL_ON
	//XChannel 通道层专项单元测试（点容器/链路虚槽/	//地址映射边界/装配失败路径）：进程内假链路，
	//**不依赖传输层**（实现于 xchannel_test.c）
	int XChannelTest_run(void);
	void XChannelTest(XVariant* data);
#endif
#if XPROTOCOL_ON && XVFD_ON
	int XVfdM512Test_runEx(const char* ptyPath);
	int XVfdM512Test_run(void);
	void XVfdM512Test(XVariant* data);
	int XVfdBus485Test_runEx(const char* ptyPath);
	int XVfdBus485Test_run(void);
	void XVfdBus485Test(XVariant* data);
	int XVfdAtv61Test_runEx(const char* ptyPath);
	int XVfdAtv61Test_run(void);
	void XVfdAtv61Test(XVariant* data);
#endif

	//PLC/S7 协议（离线单测 + 集成测试，实现于 XS7Test.c；随 XPLC/XS7 裁剪联动）
#if XPROTOCOL_ON && XPLC_ON && XS7_ON
	void XS7TpktTest();
	void XS7CotpTest();
	void XS7PduTest_Read();
	void XS7PduTest_Write();
	void XS7PduTest_Setup();
	void XS7AddressTest();
	void XS7ValueTest();
	void XS7ControlTest();
	void XS7SessionTest();
	void XPlcReplyPublicApiTest();
	void XTestMenu_XS7Test(XTestMenu* root);
	/* 一键入口：离线单测全集（--test xs7-unit）；真机/模拟器集成测试（--test xs7-plc，需 XS7_PLC_IP 可达） */
	bool XS7Test_runAll(void);
	bool XS7Test_integration_run(void);
#endif /* XPROTOCOL_ON && XPLC_ON && XS7_ON */

	void XMqttTopicNameTest();
	void XMqttTopicFilterTest();
	void XMqttStringPairTest();
	void XMqttUserPropertiesTest();
	void XMqttMessageTest();
	void XMqttPublishPropertiesTest();
	void XMqttMessageStatusPropertiesTest();
	void XMqttConnectionPropertiesTest();
	void XMqttSubscriptionPropertiesTest();
	void XMqttAuthenticationPropertiesTest();
	void XMqttSubscriptionTest();
	void XMqttClientTest();
	bool XMqttDataLayoutTest_run(void);
	int XMqttPublicApiTest_run(void);
	void XMqttPublicApiTest(void);
	void XMqttTcpServerIntegrationTest(void);
	void XMqttTcpClientIntegrationTest(void);
	void XMqttMemoryLifecycleTest(void);
	bool XMqttServerUnitTest_run(void);
	bool XMqttTcpServerApiUnitTest_run(void);
	bool XMqttTcpServerProcess_run(void);
	bool XMqttTcpClientProcess_run(void);
	bool XMqttTcpInteropTest_run(void);
	bool XMqttTest_runAll(void);
#endif // DEMOTEST_ON

#ifdef __cplusplus
}
#endif	
#endif
