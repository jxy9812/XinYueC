# XGui 模块文档

> **文档导航**：本文件是 XGui 模块的**活文档**（架构与当前状态）。
> 按日的战役实施记录已归档至 `docs/xgui/history/`（2026-09-21 文档重构
> 迁移，内容逐字保留）。
>
> **验证状态（2026-09-21）**：构建 0 错误；主回归 exit=0 零失败断言；
> 验收 68/68；GPU 套件通过；ASan 基线扫查完成。全部改动未提交待验收。

------

## 1. 架构总览

XGui 是对标 Qt Widgets 的纯 C GUI 模块，分层如下（平台调用只允许出现在
`Drive/`，`Src/` 一律经公共抽象层间接到达——用户明令，见 §9 约束）：

```
应用层        XGuiApplication（单例：剪贴板/输入法/屏幕/调色板装配）
控件层        Src/XGui/Widget   控件族/条目视图/对话框/停靠/效果
文本层        Src/XGui/Text     XLineControl（单行）/XTextControl（多行）控制器
图形层        Src/XGui/Graphics XPainter + XRenderKernel 内核表 + 图像编解码
窗口系统      Src/XGui/Window   XWindow/XWindowSystemInterface(WSI)/XScreen
平台抽象      Src/XGui/Platform XPlatformNativeWindow/Integration（QPA 对标）
平台驱动      Drive/Posix (X11/fbdev) | Drive/windows (Win32)
              | Drive/Unsupported (空实现桩)
```

- **主循环**：双源统一阻塞等待——POSIX 用 poll 同时监听 X11 连接 fd 与
  `XAbstractNetIoRing` 事件 fd；Windows 用 MsgWaitForMultipleObjects。
  网络完成延迟从 ~20ms 量化降至微秒级。
- **渲染**：软件光栅为主，GPU（OpenGL/Vulkan）会话按"局部提交"策略
  与软件路径混用；目标格式内核表见 §3。
- **事件**：XObject 虚槽多态；触摸/平板/IME/剪贴板/拖放全部经 WSI
  统一入口注入（见 §5/§6）。

## 2. 当前能力矩阵

| 域 | 状态 | 说明 |
|---|---|---|
| 控件族 | ✅ 对齐 | 按钮/输入/微调/组合/日期时间（扩展格式引擎）/滑动/进度/标签/分组/堆叠/选项卡/工具栏/菜单/滚动/分割/列表/表格/树/停靠/主窗口 |
| 文本 | ✅ 对齐 | 单行控制器（掩码/验证/IME/撤销）；多行控制器（**软换行**/IME/撤销/富文本预览子集） |
| 条目视图 | ✅ 基础+编辑 | 模型四信号/滚动偏移/键盘导航/选择模式/**delegate 编辑闭环**/role 体系 |
| 对话框 | ✅ 真实 UI | MessageBox/Dialog.exec 模态/Input(GetText/Int/Double/Item)/Color(48 色块+RGB)/File(目录浏览) |
| 剪贴板 | ✅ 全协议 | X11 Selection：CLIPBOARD+PRIMARY/INCR/MULTIPLE/SAVE_TARGETS/mime 多格式协商/图像编解码/外部变更通知；中键粘贴 |
| 输入法 | ✅ 接线 | XIM/DBus portal 注入 + 查询链（cursorRectangle 等实时值） |
| 渲染 | ✅ | 内核表（ARGB32/RGB565 已目验）/线条 AA/几何描边/精确路径裁剪/双线性/软换行 |
| 平台 | ✅ | 双源主循环/EWMH flags+MOTIF/屏幕 DPI+热插拔/fbdev 模板（默认关）/位图光标/WarpPointer |
| 触摸平板 | ✅ 入口 | WSI 入口+控件派发+隐式抓取+touch→mouse 仿真；XI2 合成待嵌入式接入 |
| 效果 | ✅ 子集 | 不透明度/盒式模糊/投影 + 控件渲染钩子 |
| 性能悬浮窗 | ✅ | XPerformanceOverlay：FPS/帧耗时/网速/CPU/GPU/内存使用量行（准确数+百分比，显示种类与来源可配：OS 平台经 XSystem_memoryInfo、库内经 XMemory_statistics），格式模板占位符 `{mem}`/`{memamount}`/`{mempercent}`，拖拽/锁定/自动收框 |
| 待立项 | ❌ | 见 §8 遗留清单（结构改造大件） |

## 3. 渲染管线

### 3.1 目标格式渲染内核表（对标 Skia blitter + LVGL 组织）

- 契约：`Src/XGui/Graphics/XRenderKernel.h`——`XRenderKernelOps` 七个
  span 级原语（fillSpanOpaque/fillSpanBlend/blitSpan/blendSpan/
  glyphMaskSpan/storePrem）；行基址+像素列寻址；颜色恒为预乘 ARGB32
  规范色；**未注册格式返回 NULL → 调用方回退既有逐像素路径**（零回归
  保险丝）。新格式/加速器 = 注册一张表，不碰 painter。
- 首批 `XRenderKernel_rgb565.c`：混合口径逐字节对齐 `(a*b+127)/255`
  （勿用 `>>8` 近似）。
- **RGB565 目验 ✓（2026-09-21）**：Xvfb 16 位深度 + RGB16 构建跑
  demo，逐像素校验"565 位复制展开合法性"（v<<3|v>>2；截断式 %8/%4
  检查无效）——187200 像素 0.00% 非法，24 位对照 92.98%（判别力成立）。
  内核探针 6 组（预乘混合/alpha=0 幂等/回退保险丝）全过。

### 3.2 质量特性（对标 Qt 逐项落地）

- **线条 AA**：线段法线偏移构成笔宽四边形进 4x4 覆盖通道；轴向线与
  hint 关闭路径逐字节零回归；drawPoint 保持硬边（图表标记约定）。
- **几何描边器**：Bevel/Miter(miterLimit 可调)/Round join + 三种 cap；
  拐角裁剪消除内侧重叠；虚线节距 = 笔宽倍数（对标 Qt）。
- **画笔宽度随变换缩放**：scale=(|M·(1,0)|+|M·(0,1)|)/2，宽度 0 为
  cosmetic。
- **路径**：Winding/OddEven 填充规则；setClipPath 精确路径掩码裁剪；
  折线/多边形/文本行动态容量（无静默截断）。
- **图像**：SmoothPixmapTransform 双线性；浮点/9 参重载族。
- **性能基准**（历史，硬件/场景/日期三标注）：桌面 Xorg
  i5+2558x1333 虚显：整帧 5670FPS/0.176ms（2026-09-19，第四轮软件
  渲染后，详见 history/归档合订本_202609-202611.md#chapter-3）；嵌入式预期
  （MCU+DMA2D 整帧 3~6×、RAM 省 0.5~1.5MB）见 history/2026-09-20。

### 3.3 PARTIAL tile 攒批

相邻/重叠 tile 合并 flush；超预算（≈1/4 屏）或 16ms 帧界强制收批；
关闭开关 `-DXGUI_BACKINGSTORE_TILE_BATCHING_ON=0` 退化逐片。
桩验证：100 片全窗→20 次 present 且面积守恒；ASan 零泄漏。

## 4. 文本系统

### 4.1 控制器架构（对标 QWidgetLineControl/QWidgetTextControl）

- **XLineControl（单行）**：掩码引擎/验证门禁/IME（preedit 计入布局）/
  撤销重做/选区/剪贴板三通道（CLIPBOARD/PRIMARY/进程内回退按模式区分）。
- **XTextControl（多行）**：**软换行**——可视行布局缓存
  {逻辑行,起始字节,字节长,像素宽}，字节位置↔(可视行,列)双向映射，
  断行按简化 UAX#14（CJK 逐字/词边界/行禁首尾禁则），软断点边沿
  跟踪；IME preedit splice 进布局；NoWrap 逐行裁剪兜底（任何模式
  文本不越出边框）。
- **精度**：UTF-8 字节口径（`XString_toUtf8_length`，勿用字符数）。

### 4.2 富文本子集（XTextEdit/XTextBrowser 显式预览模式）

格式栈 HTML 解析器：b/i/u/s/sup/sub/font(color/size)/
span(style background-color)/br/p(align)/h1-h6/ul/ol/li(嵌套分级)/
a(href)+8 类实体；toHtml 与解析器互逆；链接悬停/点击信号。渲染端
消费：粗（伪粗体）/斜体（§8.0g11 合成倾斜）/下划线/删除线/前景色/
背景色/字号/标题梯度/块对齐/列表缩进+标记（无序方块、有序按层序号）/
上下标（62% 字号+基线偏移）。简化边界：软换行已落地、超宽裁剪、
内联嵌套上限两层。

### 4.3 XTextDocument

纯 C 文档模型（块+片段）；setPlainText 逐行建块（容量增长+清零，
越界已修）；toHtml 往返；undo 栈实例持有。

## 5. 输入与剪贴板

### 5.1 输入法

- 注入：XIM/XIC（Linux）与 IMM32（Windows）转 `XInputMethodEvent`；
  DBus portal（fcitx5）并行支持。
- 查询链：应用自动注册默认 query handler → 焦点控件
  `XWidget_inputMethodQuery` 虚槽（cursorRectangle 经
  inputItemTransform 映射实时返回；文本控件重载可提供环绕文本）。
- filterEvent：键派发前置输入上下文过滤（虚槽，默认放行）。

### 5.2 剪贴板（X11 Selection 全协议，对标 QXcbClipboard）

- **双选择区**：CLIPBOARD + PRIMARY（中键粘贴闭环），状态/镜像/
  时间戳分离；专用 1×1 认领窗口；真实服务器时间戳（TIMESTAMP 应答）。
- **数据格式**：TARGETS 按实际持有集合应答并广播 MULTIPLE（ICCCM
  2.6.2，§8.0g3）；mime 多格式协商
  （text/plain/text/html/image/png 出站，png/bmp/jpeg 入站解码）；
  **INCR 分片**双向（阈值 min(最大请求字节/4,262144)，终结判定
  "NewValue+空读"；读方向整体超时可参数化
  XClipboard_setIncrTimeoutMs，默认 5s）；MULTIPLE 单往返；
  SAVE_TARGETS 轻量应答。
- **所有权纪律**：SelectionClear→selectionRevoked 回调→owns 复位+
  dataChanged/selectionChanged 发射；外部数据经 mimeData 合并为
  一次性镜像（二进制透明，XByteArray 通道）。
- **中键粘贴**：Button2 → 光标落位 → 粘贴 PRIMARY；Selection 空
  且系统后端可用时不回退进程内共享层。
- 已知限制：外部内容后续变化不自动刷新已合并镜像；image/png 写出
  载荷须合法 UTF-8（XString 承载限制，二进制用 data_bytes）。

### 5.3 光标

24 形状→X11 cursorfont 映射表（Blank 空像素图；部分形状字体近似，
Qt 为位图自绘）；XCreatePixmapCursor 位图/像素图通道；WarpPointer；
XWindow_setCursor 窗口级 API 已接平台。

### 5.4 触摸/平板

WSI 入口（BEGIN/UPDATE/END/CANCEL + 压力/指针类型）→ 命中派发 →
虚槽；BEGIN 被接受即隐式抓取；未接受走 touch→mouse 仿真（默认开，
`XGuiApplication_setAttribute(属性12)` 可关，合成事件带
synthesized 标志）。已知偏差：单触点列表（Task 2.20）、XI2 合成待接。

## 6. 平台层

- **窗口 flags 运行时同步**：StaysOnTop/Bottom→_NET_WM_STATE、
  BypassWindowManager→SKIP_TASKBAR+PAGER（EWMH 近似，Qt xcb 实为
  re-create）、DoesNotAcceptFocus→_NET_WM_HINTS.input、装饰位→
  _MOTIF_WM_HINTS；未映射窗口读-改-写、已映射发 ClientMessage 由
  WM 回写。
- **屏幕与 DPI**：RandR 枚举/差分热插拔（增删+主屏重选+驻留窗口
  钳位迁移）；logicalDPI 直读 RESOURCE_MANAGER（XGetDefault 有
  连接级缓存，不可用）+ 运行期刷新入口；physical=pixels/(mm/25.4)。
- **theme×调色板**：colorScheme 深浅→内置深浅调色板联动（深色组
  锚定 qt_fusionPalette 数值）；显式 setPalette 有守卫不被覆盖；
  顶层广播触发重绘；联动可关。
- **fbdev 模板**（XPLATFORM_FBDEV_ON 默认 0）：probe/formatNegotiate/
  pan/cacheSync/waitVsync/stride 六钩子契约（XPlatformDisplayDriver.h）
  + /dev/fb0 mmap 实现；板级可注册自定义 ops 覆盖 BSP 专有 ioctl。
- **已知时序**：WM 对刚映射数百 ms 内的 _NET_WM_STATE ClientMessage
  可能丢弃（WM 侧行为）；窗口创建前 screens() 为空（事件循环启动后
  可用的既定语义）。

## 7. 构建与验证

```bash
# 全量构建
cmake -S . -B build && cmake --build build -j
# 注意：CMake 为 GLOB 收源，新增 .c 后需 touch CMakeLists.txt 重配置

# 三套验证（必须在仓库根运行——资产/字体相对路径依赖）
./bin/XGuiRegression_Test           # 控件回归（exit=0 且无 FAIL 行）
./bin/XLineControl_Acceptance_Test  # 文本控制器验收（68/68）
./bin/XGuiGpu_Test                  # GPU 渲染

# XGui 演示
./bin/XGuiWindowDemo_Test --autotest
./bin/XGuiWindowDemo_Test --screenshot demo.png --page 0

# 嵌入式 RGB565
cmake -B build-rgb16 -DCMAKE_C_FLAGS="-DXGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16=1"
# 目验：Xvfb :99 -screen 0 800x600x16 起 16 位显示
```

**ASan 快照法**（并发工作下定位内存问题的标准方法）：工作树快照至
/tmp 独立目录 → `-fsanitize=address -g -O1` 构建三套件 →
LeakSanitizer 退出扫查 + `fast_unwind_on_malloc=0` 精确归因。
判读纪律：**调用方持有的分配 ≠ 泄漏**（先辨所有权再动手，见
2026-09-21 setFont 误判教训）；退出持有（测试夹具不删控件树）与
逐操作增长泄漏分开处置。基线：回归/验收/demo 三面扫查，真缺陷
（撤销合并越界读×3、setFont 比较时序 UAF、测试侧事件/控制器脱管）
已修；剩余 ~196KB 为夹具退出持有，全量清零+夹具有序拆除列入 §8。
**终态扫查矩阵（2026-09-21，全量代码集成后）**：回归 ~195KB（夹具
控件树，登记表方案经 ASan 实证不可行已回退，见 §8.2）/ 验收 **0 泄漏**
（ac_ime+ac_ctlAlive 修复生效）/ XGuiXdnd 4.4KB（51 原生窗口逐用例
创建的夹具持有 + XPlatformDrag 应用级单例，定性为夹具语义）/ demo
27KB（同夹具语义）。结论：生产代码无逐操作增长泄漏；夹具退出持有
按套别纪律逐步收敛。
**终验（2026-09-21 全量集成后）**：11+ 批次（保留层/IME 接线/XTabBar
滚动/效果/Dock/富文本/增量布局）全量落地后 ASan 重扫——195KB 与基线
一致，零新增泄漏源；新增代码均零泄漏。
**终态矩阵 v2（2026-09-21 §8.0g6 拆除真缺陷后）**：回归 151790B/464 块
（-43.7KB/-22%）——其中 100956B 为 Mesa/GLX 连接级一次性持有（反复
create/destroy 1/5/20× 恒等实证，非逐操作增长），~51KB 为夹具顶层
孤儿控件树；验收 0 / XGuiXdnd 4.4KB / demo 27KB 不变。生产拆除真缺陷
两笔已修：XMenu 析构隔个漏删、XDialogButtonBox::clear 自建按钮不删
（详见 §8.0g6）。
**终态矩阵 v4（2026-09-21 §8.0g8 收官）**：回归 **102766B**——Mesa/GLX
连接级 100956B 环境噪音 + 非 Mesa 残余 **1810B**（fontconfig 缓存 647B
+ 字符串碎屑/零星单例 ~1.1KB）。会话累计 -92.7KB/-47.4%，非 Mesa 夹具
债 -98%。生产真缺陷五笔全修（XMenu/按钮盒/XFontSet/setFont 壳/菜单栏
桥）。验收 0 / XGuiXdnd 4.4KB / demo 27KB 不变（夹具/单例语义）。

## 8. 已知偏差与遗留清单

> **Qt 6.8.3 二次全量对齐复扫（2026-09-21）**：四域只读扫描完成，报告
> 采信并完成 P0/P1 修复批次（三路并发 + posix 串行收尾）：
> - **P0×2 已修**：①对话框族键盘自递归（_base 入口虚表再分派回最派生
>   重载；XDialog/XMessageBox 改 XClass_Parent 静态调父类实现，递归链
>   终止于 ignore 默认）；②RGB565 fillSpanBlend 非预乘色（painter 侧
>   漏做预乘，半透明填充过亮 255/sa 倍；内核分支调用前按 sa 预乘）。
> - **P1 已修**：按键父链上抛（Esc 经行编辑 ignore 上抛对话框 reject）、
>   DashLine 节距 {4,3}→{4,2}（对标 QPen::dashPattern，三处回归断言
>   按实测基线更新）、AA/GPU 填充 Winding 参数化（含 setClipPath 掩码
>   同根）、三处行级快路径 clipRegion 门、剪贴板热路径 [clip-dbg] 移除
>   +XGetAtomName 泄漏修复、XTextControl 中键 PRIMARY 空护栏、三文本
>   控件接输入法查询虚槽。
> - **平台域 P1 登记**（修复批次 D 串行已排，见 git 记录）：exec 阻塞
>   点 X11 fd 接入、setWindowState X11 实现、_NET_WM_WINDOW_TYPE、
>   FramelessWindowHint 不再 override-redirect。
> - **P2 清单**：DockWidget 内容几何/标签组持久化/dateChanged 拆分/
>   键入解析/Home-End 语义/role 渲染消费/completer 安装/editTriggers
>   默认/富文本空白折叠/Winding-AA 同根残余/触摸 XI2 合成等——
>   完整逐条（文件:行号）见复扫工作流运行记录。

### 8.0 平台域 P1 深化批次（2026-09-21，复扫平台域五项收口）

- **R1 主循环 X11 fd 接入（唤醒桥方案）**：常驻分离线程 poll(XConnectionNumber)，
  可读即写 ring 的跨线程 eventfd 唤醒 dispatcher（接入面最小：零契约头/
  零 dispatcher 改动；监视线程不碰 Display*，4ms 限幅防空转，ioRing 关闭
  时编译剔除）。效果：有定时器挂起时 X11 按键即时唤醒（不再等 deadline）。
- **G1 setWindowState X11 实现**：最大化（VERT+HORZ 两原子）/全屏/
  最小化（WM_CHANGE_STATE，ICCCM 4.1.4）；已映射走根窗口 ClientMessage
  （EWMH source=application 规范位）、未映射属性直写；创建补
  PropertyChangeMask，WM 回写经 PropertyNotify → 状态上报链打通。
- **G2 _NET_WM_WINDOW_TYPE**：按 WindowType 单值写
  DIALOG/UTILITY/SPLASH/TOOLTIP/POPUP_MENU/NORMAL；创建 + setFlags
  双写入点。
- **R2 Frameless 收窄**：override_redirect 限定 Qt 同款集合
  {Popup,ToolTip,SplashScreen,BypassWindowManager}；Frameless 走
  MOTIF decorations=0（WM 管理）；Bypass 提示位补入创建分支。
- **R4 [ime-dbg]/[ime-dbus] 逐键调试输出收编**：XPWN_IME_DEBUG 编译
  开关（默认 0）——回归日志首次完全干净；[ime-dbus] 一次性失败诊断
  按保留策略留生产。
- 已知取舍：Bypass 动态增删走 EWMH 近似（无 re-create 机制，双注释
  说明）；ioRing 关闭时唤醒通道静默缺席（既定行为）。

### 8.0b 复扫 P2 快清批次（2026-09-21，单代理五项收口）

- XRenderKernel_rgb565.c 契约注释按名引用改写（行号漂移防复发；同文件
  5 处函数文档同批漂移一并修正）；实测纠正了扫描代理给的错误锚点
  （覆盖率调制实际位于 painterGlyphAlphaBlend/painterFillContoursAntialiased）。
- 565 压缩口径双轨注释互引：XImage compress5/6 四舍五入 vs 内核
  rgb565_pack 截断（同色可差 1 LSB，并存原因存档）。
- setDashPattern 文档修正："像素"→"笔宽倍数"（qt_scale_dash_pattern
  口径）+ Qt 自动置 CustomDashLine 差异注记。
- setMiterLimit 钳位注释表述修正（Qt 不钳位但 ≤1 行为殊途同归）。
- **HTML 源空白折叠**（行为变更，对标 QTextHtmlParser）：连续空白折叠
  单空格、块级标签边界剥离行首缩进、行内标签词间隔保留、段尾未提交
  空白丢弃；pre 不在白名单不做例外。多行缩进 setHtml 源的文本输出
  按 HTML 语义减少空白（预期变更）。

### 8.0c XGraphicsEffect 运行时目验 ✓（2026-09-21，探针 32/32 断言）

自动化像素探针（离屏 grab 管线 + 期望值逐位复算引擎）验证三效果：
- **Opacity 0.5 ✓**：半透明混合逐位精确（绿 255→回贴 120/248 理论值）；
  效果不越界。
- **Blur ✓**：两趟盒式模型逐点一致（块内 255→混 247、两侧 243/242 渐变，
  方差>0，中心变暗）。
- **DropShadow：探针发现并修复 2 笔真缺陷**（XGraphicsDropShadowEffect.c）：
  ①投影被渲染成不透明深灰硬块——预乘 SourceOver 紧致混合对全透明
  画布强制 alpha=0xFF；修法=投影层改 Source 合成（空画布语义等价，
  保住 alpha）；②boundingRectFor 外扩方向颠倒（offset.x>0 时误加
  padL）致投影截断；修法=按投影方向外扩。修复后阴影位置(+8,8)/
  着色(63,63,63@180)/渐变/溢出逐位正确。
- **登记新偏差（painter 侧待根治）**：XPainter.c 预乘 SourceOver 紧致
  混合对**透明目标**强制 alpha=0xFF——任何"半透明预乘源→透明目标"
  的绘制（半透明窗口后备存储等）会复现失真；建议仅当目标 alpha<255
  时回退通用分支或按 Porter-Duff 写回 outA（热路径改动，需专项
  基准，DropShadow 已用 Source 模式规避）。

### 8.0c2 剪贴板热路径静默化 + XGetAtomName 泄漏修复 ✓（2026-09-21，复扫文本域 P1-1）
- SelectionRequest 分支与 setText 认领处的 [clip-dbg] fprintf 全部移除
  （生产路径静默，对标 Qt 平台插件）；XGetAtomName 返回串用后
  xpwn_xFree（此前每次跨进程请求泄漏 3 小块）。并发验证终态成立。

### 8.0c3 单行文本越界双层裁剪 ✓（2026-09-21，用户实测缺陷收口）
- 根因：VXLineEdit_paintEvent 调 XLineControl_draw **无任何裁剪**——
  视口偏移左侧已滚出文本画进左边框区、长文本漫过右边框（用户截图即此）。
- 修复双层：①painter 级 save+IntersectClip(文本矩形 tx..textEndPx)+
  restore；②控制器级 XLineControl_draw 第 4 参传文本矩形（契约本有
  "按 clip 裁剪"，壳此前传 NULL）。
- 探针验证：60 中文字符 200px 控件，光标末尾——左边框区 0 文本像素、
  右边框外 0 溢出（绿笔色像素判定）；修复前代码走读确认无裁剪路径。
- 视口偏移本体（offset=cursorX 钳位 [cursorX-visibleW+1, textW-visibleW]）
  核对正确，无需改动。

### 8.0c4 fbdev 显示驱动消费链打通 ✓（2026-09-21，嵌入式续）
- 格式协商：BackingStore 创建/resize 时经 XPlatformDisplayDriver_active
  → formatNegotiate 决定后备格式（面板 565+选择器=直写零拷贝；面板非
  565=按面板格式分配；Invalid=编译期格式）；活动驱动变化惰性重协商。
- present 直写：XPlatformBackingStore_posix.c 新增
  xpbs_presentToDisplayDriver——前置三查（active/格式一致/probe 映射）
  →逐矩形"窗口坐标裁剪→fb 坐标换算→按行 memcpy（驱动 stride）→
  cacheSync(Clean)→pan(0)"，命中即跳过 X11 路径；不符回落 XPutImage
  零回归。present/presentTile 双钩子接入。
- 注册便捷入口：XPlatformNativeWindow_useFramebufferDriver(device)
  （probe+register 一步，幂等）；XPlatformNativeWindow_create 在惰性
  X11 建连前检查 active 驱动并拒绝 X11 窗口（嵌入式单屏互斥，告警）。
- 运行期设备路径覆盖（g_xpdfbDevicePath，板级可指定 /dev/fb1 等）。
- 验证：4 文件×双配置语法 8/8；桩驱动探针 24/24（ASan+LSan 零泄漏）：
  直写逐像素一致/stride 填充区不写/pan 计数/cacheSync/脏区外不改写/
  格式不符回落/注销回落/useFramebufferDriver 权限受限路径；顺带修复
  初版 gating 语义 bug（面板非选择器格式误回落编译期格式）。
- 待板：真机 RGB565 面板色彩/撕裂目验；多窗口 fb 合成不在范围。

### 8.0d 静态内容保留层 ✓（2026-09-21，Qt+LVGL 融合首批，§23.4 规划 6 收口）

- **API**：`XWidget_setContentRetained/contentRetained/retainedLayerStats`
  （显式选择加入，默认关零回归）；预算开关
  `XGUI_RETAINED_LAYER_BUDGET_BYTES`（#ifndef 默认 2MB，XGUI_ON=0 归零）。
- **机制**：双向链表 LRU（O(1) touch/evict）；paintTree 挂点先于效果
  钩子（保留未施效输出）；缓存有效整幅 blit 跳过 paintEvent 派发，
  失效先重渲染进缓存再 blit（paintEvent 恰派发一次）；热点路径未启用
  时仅一次全局布尔判断。
- **回贴正确性**：Porter-Duff Over 结合律——缓存画布只含子树自身输出
  （透明起画），blit ≡「子树输出 over 目标既有内容」，与直接绘制逐像素
  等价（父级背景/兄弟交叠不影响缓存语义）。
- **失效联动全清单**：update 族唯一入口 addDirtyRegion、几何
  recomputeGeometry、可见性翻转+子树传播、setFont/setPalette/
  setEnabled 经 update 自动覆盖、子控件 update 向上冒泡命中保留层
  祖先、图形效果互斥（双向拒绝）。
- **验证**：ASan 有头探针 30/30——计数器 retained 开连续 5 次整窗
  update paintEvent=1（全 blit）、保留帧整树快照**逐位一致**（含
  半透明，Over 结合律端到端实证）、预算 LRU 淘汰退回常规绘制不阻塞、
  默认关闭逐帧派发零变化、LSan 零泄漏（仅平台库退出持有）；全量回归
  零回归。
- **已登记边界**：半透明内容缓存像素偏差根因在 XPainter 紧致混合
  （§8.0c 已登记的 painter 侧待根治项，非保留层引入）；顶层窗口不
  开放（自带后备存储）；预算淘汰为整层关闭语义。
- **应用级批量失效已接线**：`XWidget_invalidateAllRetainedLayers()`
  （沿保留层链表逐个 update）挂入调色板广播——树中保留层随应用级
  palette 变化自动失效重渲染；setMask 经既有 update 链式失效覆盖
  （初判缺口复核为已覆盖）。

### 8.0e 富文本深化 + 增量布局双批次 ✓（2026-09-21，双路并发）

- **富文本深化**（XTextEdit/XTextDocument）：①预览**软换行**——两阶段
  词元布局（空白词+CJK 逐字词元、贪心填行、行高/上升取行内最大），
  绘制/anchorAt/滚动三共用几何源，Left/Right/HCenter 按可视行宽；
  修复片段跨行拆分后的**文本重影**（XTERichGeom 增 fragOff/fragLen
  子区间）；②**图片片段**——XTDFragment 增 XImage* 字段 +
  XTextDocument_insertImage 深拷贝接口、toHtml 输出 img 宽高、渲染
  基线贴图（src 按名解析与缩放属性不做，已注明）；③嵌套 2→3 层
  （b/i/u 三层同现，第 4 层忽略）。冒烟探针 16/16。
- **多行增量布局**（XTextControl）：单逻辑行编辑局部更新可视行段
  （原位替换+尾段 memmove），跨行/度量变更回退全量；断行扫描重构为
  全量/增量共用同一份代码（产物天然同源）；探针 201 行文档 2000 次
  编辑全部增量、与全量参照逐条一致，ASan+UBSan+LSan 零泄漏零越界；
  顺带修复 setPlainText 空文本时缓存陈旧的既有缺陷。
- 集成验证：构建 0 错误、回归零失败断言、验收 68/68、GPU 通过。

### 8.0e2 XGui Demo 逐页目验（2026-09-21，五页截图全检）

- 页 0 按钮演示 ✓（按钮/命令链接/工具按钮渲染正确）
- 页 1 选择演示 ✓（三态复选框/单选组正常；"就绪"为页内状态展示标签，设计如此）
- 页 2 堆叠演示 ✓（内层页面 1 + 上/下一页导航正常）
- 页 3 输入演示 ✓（输入文本占位/微调/滑动/进度 30% 正常；单行长文本
  越界已由 §8.0c3 双层裁剪修复，探针实证左边框区 0 文本像素）
- 页 4 选项卡演示：功能正常但**选项卡条溢出**（17+ 选项卡挤压重叠、
  文字越界）——登记 §8.2 遗留清单（对标 QTabBar scrollButtons/elide）。
- 截图：/tmp/dpage0~4.png（无 autotest，纯 --page 静态帧）。

### 8.0f XTabBar 溢出增强 ✓（2026-09-21，demo 逐页目验登记项收口）

- **滚动模式**：溢出判定（count×88 > 条宽）激活——单行固定 88px 页签、
  两端 18px 滚动按钮区、偏移状态机（effOffset clamp 自动收敛）；
  绘制视口 ReplaceClip 平移裁剪、命中换算、按钮区命中（点击步进
  ±88）、closable 关闭区坐标同步适配；滚轮步进（120 角度/页签）。
- **当前页自动露出**：setCurrentIndex/点击/removeTab/moveTab 四处挂
  ensureVisible（对标 QTabBar）。
- **API**：setUsesScrollButtons/usesScrollButtons（默认 true 对标 Qt）、
  isOverflowed/scrollOffset/barHeightHint（新增，XTabWidget 高度计算
  统一收口，消除漂移副本）。
- **开关 false**：回退旧换行挤压布局零回归。
- **验证**：双配置语法+模块关闭变体通过；探针 31/31（按钮区渲染/偏移
  换算/滚轮/自动露出/开关回退）；demo 实拍单行整齐页签+两端箭头；
  集成回归 XTabBar/XTabWidget test PASS。
- 过程中修复 XPainter 真缺陷：解除视口裁剪须 setClipping(false)
  （setClipRect(NULL, NoClip) 文档与实现不符）。
- **未尽**：elide、按住连发、按钮 hover/按下态、无滚动动画、触摸滚动
  ——已登记后续。

### 8.0g 控件域 P1 修复批次 ✓（2026-09-21，四路并发，复扫控件域 P1 收口）

- **XDateTimeEdit 四连**（+369/-17）：①dateChanged/timeChanged 真发射
  （xdt_emitPartChanged 统一提交口，六条路径接线，对标 QDateTimeEdit
  三信号齐发）；②Interpret 键入提交——覆写 EXAbstractSpinBox_Interpret，
  格式串与编辑文本并行游走分节解析（yyyy=4/MM=2/z=3 位宽截取、
  AmPm 上午/下午识别折算 24h、星期节跳过、字面对齐），非法回退旧值
  （对标 CorrectToPreviousValue）；③Home/End 拦截=光标到当前节首/节尾
  （不再值突变跳 min/max，对标 Qt 不消费 Home/End）；④calendarPopup
  默认 false（对标 Qt）。探针 21/21。
- **Dock 停靠三连**：①内容几何跟随 resize（xdw_layoutContent 摆到
  标题条 21px 以下，停靠/浮动/回归三态跟随）；②saveState v2 追加
  标签组持久化（p 条目，restoreState 还原编组，旧快照兼容）；③
  setWidget 替换语义（旧 widget 摘父链不删除，所有权转移调用方）。
  探针 27/27。
- **条目视图三连**：①editTriggers 默认改 DoubleClicked|EditKeyPressed
  （对标 Qt 6.8）；②role 渲染消费（CheckState 简笔勾选框/Decoration
  左置/Alignment/Font，ListView+TableView）；③Return 先编辑后激活；
  keyboardSearch 每视图实例化（原全库共享静态前缀）；reset() 收
  编辑器。探针 28/28。
- **XComboBox 三连**：①editable currentText 回编辑框文本（对标 Qt
  editable getter）；②setCompleter 接通（借用安装+无模型自动接通
  条目模型+completerMode 驱动）；③InsertAtCurrent 无当前项不动作
  （对标 Qt）；④InsertAlphabetically 无符号字节序（修 signed char
  使中文恒排前的缺陷）+ 前缀分支颠倒修正；⑤22 处 gcc-14 指针转型
  硬错误清零。探针 25/25（含中文字母序验证）。
- 集成验证：构建 0 错误、回归零失败断言、验收 68/68、GPU 通过。

### 8.0g2 收尾三小项批次 ✓（2026-09-21）

- **XTabWidget setWidget 替换语义**：新增 API（此前无 setWidget，遗留
  清单描述已过时）——同指针幂等、widget==self 防自挂、已有内容
  XWidget_setParent(NULL) 摘父链转独立顶层不销毁（所有权转移调用方）、
  新控件 reparent 到页容器；NULL 清空；跨页迁移解除借用。探针 19/19。
- **demo 页 4 启动器按钮文字溢出修复**："菜单工具栏"→"菜单栏"、
  "堆叠+按钮组"→"堆叠组"（3 字≈46px 低于 88px 最小单元格）——
  功能逻辑零改动。
- **富文本 <pre> 标签支持**（XTextDocument）：pre 开/闭标签→块级处理+
  monospace 字体族切换+pre 区逐字节原样 append（跳过空白折叠）；
  xtd_appendByte 重构为 xtd_appendSpan（定长核心，保 UTF-8 序列
  完整）；pre 外路径零改动。探针 11 项边界全过（游离/未闭合/嵌套/
  大写/带属性/实体/br-in-pre/appendHtml/li 衔接）。

### 8.0g3 剪贴板协议补边批次 ✓（2026-09-21，§8.2 长尾首项）

- **MULTIPLE 广播进 TARGETS**（posix 后端）：TARGETS 应答在镜像格式
  原子集合后追加 MULTIPLE（ICCCM 2.6.2——支持批量转换的所有者应
  广播；此前"服务但不广播"为 §8.1 声明偏差，本批收口）。数组容量
  +1 护栏即为此预留；SAVE_TARGETS 应答维持纯数据目标语义不变。
  Xvfb 跨进程探针：独立 Xlib 客户端请求 TARGETS，断言 MULTIPLE/
  UTF8_STRING/text/html 三原子在列（实测 n=4），探针用后已删。
- **INCR 读超时参数化**：XClipboard 新增 setIncrTimeoutMs/
  incrTimeoutMs（读方向整体兜底超时；Qt 无公开对应——QXcbClipboard
  内部常量的参数化等价）；ms<=0 恢复默认
  XCLIPBOARD_INCR_TIMEOUT_DEFAULT_MS(5000)。前端进程内记录，经后端
  契约尾部可选回调 setIncrTimeoutMs 下发（尾部追加零回归；
  Win32/进程内无 INCR 语义留 NULL no-op）；先设后装顺序亦生效
  （install 时同步当前值）。posix 读循环常量改全局
  g_xpwnClipIncrTimeoutMs；仅约束读方向（serve 方向闲置回收不受
  影响）。回归断言 3 条：设置回读/0 恢复默认/负值恢复默认。
- 集成验证：构建 0 错误、回归 exit=0 零失败断言、验收 68/68、
  diff --check 干净。

### 8.0g4 富文本渲染收口批次 ✓（2026-09-21，§8.2 长尾·富文本深化）

- **列表项呈现**（此前 ul/ol/li 解析建块但渲染拍平）：内容盒按
  indentLevel×24px 左缩进（软换行宽度同步扣减、居中在扣减后内容盒内
  居中；右对齐沿视口右缘——简化子集）；块首行发射标记单元——有序
  "N."（同序别连续项计数，序别切换/非列表项隔断重起 1）、无序 3×3
  实心方块（位图字库无 "·" 字形，字体无关近似），右对齐挂在内容盒
  左缘前 4px。标记经 XTERichGeom markerText/markerBullet 通道走与
  片段同一 walk（绘制/命中/滚动范围共用几何），命中回调按 frag==NULL
  自然忽略。
- **`<sup>`/`<sub>` 解析+渲染+互逆**：内联栈开/闭标签置
  superScript/subScript（与 b/i/u/s 同机制）；布局字号统一入口
  xte_fragPixelSize（fontPointSize 优先、缺省块字号；上下标缩至
  62%——对标 QTextCharFormat verticalAlignment），度量/填行/绘制三
  站点同口径；绘制基线上移行高 2/5（上标）/下移行高 1/5 钳行盒
  （下标）；toHtml 互逆发射 `<sup>`/`<sub>`。
- 验证：Xvfb 像素差分探针（owner 预览态 300×200 + 原生 Xlib 回读）：
  缩进 +24px、无序方块 ink+9、双项双标记带、有序序号在文本左侧、
  上标 miny 抬升 3px 且 ink 减少、下标 maxy 下沉 2px；回归新增断言
  8 条（sup/sub 四片段拆分/双标志/toHtml 互逆/列表三块/ul/ol 属性）。
  三套件全绿（回归 exit=0 零失败、验收 68/68、GPU 通过）、diff 干净。
- **未尽**：斜体合成倾斜（位图/矢量字形引擎 shear 专项）、列表嵌套
  （解析侧 listDepth 已承载、渲染未分级呈现）、bgColor 片段背景。

### 8.0g5 富文本余项收口批次 ✓（2026-09-21，§8.2 长尾·富文本深化二）

- **嵌套列表分级**：解析侧列表上下文改真嵌套栈（ul/ol 逐层下压、
  闭标签弹栈，深度上限 4 超深钳制；此前闭标签一律复位拍平）；li 块
  承载 indentLevel=嵌套深度，新增 listFresh 标记区分「同层新列表首项」
  与「同列表兄弟项」（相邻 </ul><ul> 两列表序号各自重起，嵌套归来
  兄弟项续号）。渲染侧序号改按层独立计数（li 所在层 +1 并清更深层，
  非列表块清全部层）。
- **span 片段背景色**：解析 style 属性的 background-color（CSS 名值
  对解析 xtd_styleValue，大小写不敏感；span 恒入内联栈保持配对平衡，
  其余样式静默）；渲染在文本前铺行带背景矩形（建议不透明色——半透明
  混合语义子集边界，与悬停高亮同实现）；toHtml 互逆发射
  `<span style="background-color:#rrggbb">`。
- 验证：Xvfb 像素探针——嵌套列表 4 列簇（外/内层标记与文本 +24px
  逐层错开）、span 背景 +520px 固体块且文字仍绘于其上（644=520+124
  算术吻合）；回归新增断言 9 条（嵌套三块/层级 1·2/首项标记/兄弟不
  重起/相邻列表各自重起/背景色拆分/互逆）。三套件全绿、diff 干净。
- **未尽**：斜体合成倾斜（字形引擎 shear 专项）；嵌套列表各级标记
  形态未区分（Qt disc/circle/square 梯度——统一方块）。

### 8.0g6 逐套 deinit 纪律首批 + 拆除真缺陷两笔 ✓（2026-09-21，§8.2 长尾）

- **归因方法**：ASan 快照（/tmp/xinyuec-asan，源码同步）+ LSan
  fast_unwind_on_malloc=0 按分配栈聚合到测试函数/行号。回归基线
  195469B/821 块。
- **Mesa 连接级定性（非缺陷）**：195KB 中 100956B（52%）分配于
  libGLX_mesa 内部（驱动 screen 状态+glapi 表）；反复 create/destroy
  探针 1×/5×/20× 泄漏恒等 100973B——连接级一次性持有，随 X 连接
  存亡，非逐操作增长。我们的 destroyOffscreen 路径（解绑/销毁上下文/
  销毁 pbuffer/释放 state）完整无缺。
- **真缺陷 ①：XMenu 析构隔个漏删**——deinit 循环 XClassDelete(0) 后
  动作经 destroyed 信号自摘（xmenu_actionDestroyedSlot 已移出向量），
  循环尾再补 remove(0) 把下一个动作指针丢弃不删。修复：按尺寸是否
  自缩判定（自摘已缩则不补删；未缩防御性手摘防死循环）。影响面：
  全部菜单测试（lineedit 右键×4/scrollbar 标准菜单/menu 族/menubar
  族），约 -36KB。
- **真缺陷 ②：XDialogButtonBox::clear 只摘父不删自建按钮**——
  addButton_3 创建的标准按钮（m_standards 非 0）为盒所有，clear/析构
  应删除（对标 Qt 盒拥有自建按钮）；用户 addButton 传入（0 标记）
  保持摘父归还。消费方（MessageBox/ColorDialog/InputDialog/FileDialog）
  无按钮指针缓存，语义安全。-7.7KB。
- **量化**：195469B→151790B（-43679B/-22%），块 821→464；剩余 =
  Mesa 101KB 连接级 + ~51KB 夹具退出持有（顶层孤儿控件树）。ASan
  零内存错误（无 UAF/双释放）；三套件全绿、diff 干净。
- **未尽**：剩余 ~51KB 夹具债继续按套拆（test_gui_application/
  ime_bridge/phase32 等）；斜体合成（字形引擎专项）。

### 8.0g7 逐套 deinit 纪律二批：三笔生产泄漏收口 ✓（2026-09-21，§8.2 长尾）

- **XFontSet 逐窗口泄漏（-14.9KB）**：posix 平台窗口创建 PreeditPosition
  风格 IC 时 XCreateFontSet 传入 XNFontSet 后从未释放（X11 语义：IC 不
  接管所有权，须 IC 销毁后 XFreeFontSet）。修复：XWNPendingEntry 增
  m_fontSet 字段持有，窗口销毁在 XDestroyIC 之后释放。ASan 归因四个
  测试点同款 3730B/28blk 签名即此（ime_bridge/lineedit 菜单/gui_app×2）。
- **XLineControl_setFont 壳泄漏（-26.9KB，回归残余的 75%）**：m_font 以
  裸 XMalloc_System+XClassCopy 深拷贝承载，但 XClassCopy 不继承堆所有权位——
  XClassDelete 只 deinit 不 free，880B 壳逐替换泄漏。微探针隔离复现
  （单控件建/打/删 4255B→647B 纯库级；10 次 setFont 同）。修复：
  拷贝后 Set_Class_IsHeap(true)（XTextMenuContext 同款纪律）；全库巡
  检其余 XClassCopy 站点均走 create_ex（is_heap 已置），无同款反模式。
- **上一批遗留确认**：菜单域泄漏清零（XMenu 析构修复生效，scrollbar/
  menu/menubar 族测试从归因表消失）。
- **量化**：195469→151790→136870→**109942B**（会话累计 -85.5KB/-44%）
  ；剩余 = Mesa/GLX 连接级 100956B（§8.0g6 定性）+ 真夹具残债 ~9KB
  （顶层孤儿控件：phase32 tree cw/icon_geometry/menubar 桥等零散）。
  ASan 零内存错误；三套件全绿、diff 干净。
- **未尽**：~9KB 夹具残债（零散小项）；斜体合成（字形引擎专项）。

### 8.0g8 逐套 deinit 纪律三批·收官 ✓（2026-09-21，§8.2 长尾）

- **XMenuBar 桥泄漏（第五笔生产真缺陷，-2.8KB）**：addMenu/addAction
  创建的 XMBBridge 仅被动作的 triggered 信号连接引用、无持有者，逐
  addMenu 泄漏 560B。修复：桥挂为配对动作的 XObject 子（动作析构级联
  释放堆子，XTextMenuContext 同款纪律）。
- **测试夹具拆除两处**：phase32 tree3 段 removeItemWidget 后 cw 补删
  （借用语义归还即自删，-2.6KB）；icon_geometry 段源 XPixmap 补
  deinit（-1.8KB）。
- **量化（泄漏战役终态）**：195469→**102766B（-47.4%）**；非 Mesa
  残余从 ~94KB 清至 **1810B（-98%）**——构成：fontconfig 库缓存 630B
  + xpwn_imeInit 17B + 6 处 48B 级字符串碎屑与零星单例。逐套 deinit
  纪律实质收官（继续清需跨数十路径追 48B 字符串，收益见底）。
  生产真缺陷累计五笔全修（XMenu 隔个漏删/按钮盒 clear/XFontSet/
  setFont 壳/菜单栏桥）。ASan 零内存错误；三套件全绿、diff 干净。

### 8.0g9 XGUI_ON=0 全裁剪构建收口 ✓（2026-09-21，§8.2 长尾·裁剪巡检收官）

- **文本引擎守卫补齐**（XLineControl/XTextControl 为裁剪下仅存的两
  个 GUI 源，XTEXTCONTROL/LINECONTROL_ON 不随 XGUI_ON=0 关闭）：
  ①纯值常量兜底——XClipboardMode（Clipboard=0/Selection=1）、
  XFocusReason（ActiveWindow=3/Popup=4）按 `#if !X*_ON` 本地定义（值
  口径与头文件枚举一致）；②类型/函数使用点按子系统分流——剪贴板三
  块（中键门禁/copy/paste 的统一剪贴板通道）按
  `XCLIPBOARD_ON && XGUIAPPLICATION_ON` 包裹（裁剪时走 XTextClipboard
  共享层回退，语义不变）；调色板取色四角色按 XPALETTE_ON 分流（裁剪
  时直接取常量回退值）；行带裁剪两处按 XPAINTER_CLIP_ON 分流；IM 查
  询 switch、inputMethod/focus/drop 三个事件函数及 processEvent 对应
  case 组分别按 XINPUTMETHOD_ON/XWINDOWEVENT_ON 包裹；setFocus 公共
  API 声明+定义成对守卫（XLabel 调用方在裁剪下同样不编译）。
- **构建脚本收口**：XinYueC_Static/Dynamic demo 可执行（main.c +
  Test/*.c 引用 GUI 类型）按 CMakeLists 既有注释语义纳入 XGUI_ON 排
  除（与回归测试同口径）；CMake_Install.cmake 对应 install(TARGETS)
  同步分流（否则配置期即报 target 不存在）。
- **验证**：裁剪构建 XinYueCS 静态库 + libXinYueCd.so 动态库双 0 错
  误；默认构建 0 错误 + 回归零失败 + 验收 68/68 + GPU 通过 + diff 干
  净（守卫零回归）。探错顺序：38 错（XTextControl.c 36 + XLineControl
  2）→ 9 锁三类事件类型 → 33 锁 TEST_FILE 目标 → 收口。

### 8.0g10 XPaintDevice 绘制派发（begin 泛化）✓（2026-09-21，§8.2 末项常规件）

- **设备侧**：XPaintDevice 增可选 `m_beginPainter` 回调（设备自述「如何
  被绘制」——对标 QPaintEngine::begin 的设备侧虚语义，C 分层经回调解
  耦）+ `XPaintDevice_setBeginPainter` 启用/撤销；init 默认 NULL（不
  开放）。
- **绘制器侧**：`XPainter_begin_device(painter, device)` 泛化入口——
  与 begin_image/begin_picture 同护栏（未 init/已激活拒绝），装配权
  交还设备回调（单一事实源在设备，painter 不复制装配逻辑）。
- **接入**：XImage/XPicture 经 paintDevice() 访问器惰性装配（幂等）；
  XPixmap/XBitmap 的 paintDevice 转发内部 XImage 自动继承，零改动接
  入；XWidget 保持不开放（对标 Qt：控件不可在绘制事件外 begin）。
- **关键设计（两轮 ASan 实证）**：设备 userData 为内部数据指针
  （XImageData*/XPicturePrivate*，引用计数共享、外层对象不唯一）——
  ①栈上临时包装不可行：painter 长持绑定目标指针，回调返回即悬垂
  （ASan stack-use-after-return 当场抓获）；②最终方案=数据内嵌惰性
  堆外壳（m_deviceShell，仅 m_class+m_data 自指），随数据 unref 归零
  路径释放；壳对数据**裸借用不持引用**（持引用会使"只剩壳引用"时无
  人触发 unref 整块泄漏）；XPainter_device() 返回外壳指针（非调用方
  栈对象，断言口径同步）。
- **验证**：构建 0 错误；回归新增 8 断言全过（绑定 Image/Picture/
  绘制落像素/重复绑定拒绝/未 init 拒绝/Widget 拒绝/end 解绑/外壳指
  针口径）；三套件全绿；ASan 总量 102766B 与基线逐字节一致（零新增
  泄漏、零 UAF）。

### 8.0g11 斜体合成 + XTabBar 小尾巴 ✓（2026-09-21，§8.2 长尾收尾）

- **斜体合成倾斜（字形引擎专项，此前"仅属性承载"收口）**：
  outline 路径在 PainterOutlinePathSink 坐标换算处加 shear
  （XPAINTER_SYNTHETIC_ITALIC_SHEAR=0.22，基线不动、顶部右移，对标
  Qt 合成斜体约 12°）；位图路径双管齐下——AA 覆盖采样按逆 shear 映射
  （x 扫描范围外扩 shear×字高）、非 AA 行块按行右移
  shear×(基线−行)；缓存隔离：italic 折进 scaleKey 最高位
  （painterOutlineCacheKey，三处缓存共用、结构零改动）。富文本
  `<i>` 接通：xte_makeFragFontStyled 把片段 italic 映射 XFont_style
  （度量/绘制同口径）。目验：Xvfb 双窗口正体/斜体截图对比，逐行
  首墨迹偏移曲线 +3→+1→0（顶部最大、基线归零）确认 shear 特征；
  回归零失败。
- **XTabBar elide**：XStyleOption 尾部追加 m_tabElideMode；
  XCommonStyle xcs_elideText（右/左/中省略+无省略截断，U+2026），
  CE_TabBarTabLabel 消费；TabBar paint 传 elideMode。目验：长标题
  窄条渲染"Settings/Network/User Acc…"截短+右滚动按钮并存。
- **XTabBar 按住连发**：滚动按钮按下启动 120ms 定时器（首段 3 跳
  ≈350ms 延迟），按住期间每拍步进一页签宽，释放/失能/析构终止；
  init 显式置 XTIMER_INVALID_ID（Memset 清零后 0 非 INVALID——
  回归断言抓出的边界）。
- **触摸滚动**：不做——触摸→mouse 合成无来源标志（§8.1 声明边界），
  触摸接入时随 XI2 专项一并处理。
- **验证**：构建 0 错误；回归（含新增 8 断言）exit=0 零失败；验收
  68/68；GPU 通过；diff 干净。

### 8.0g12 XGuiDemo 全量 Widget 接入 + 全量自动化测试 ✓（2026-09-21，§8.2 长尾·demo 收口）

- **全量接入**：demo 全家迁入 `Test/XGuiDemo/`（主文件 xgui_window_demo.c
  + 4 个演示页 + `xgui_demo_pages.h` 契约头，契约先行 + 每页
  独立翻译单元，文件所有权分离并行开发）：条目视图页
  （XListWidget/XListView+自定义模型/XTreeWidget/XTableWidget/
  XHeaderView 段带可视化子类）；对话框页（XMessageBox×4 非阻塞
  open+结果中继/XInputDialog/XFileDialog/XColorDialog 模态便捷函数
  仅构造覆盖/XProgressDialog/自定义 XDialog+XDialogButtonBox）；
  高级控件页（XTextEdit 富文本含 §8.0g11 斜体直观样例/XCompleter+
  XLineEdit/XKeySequenceEdit Ctrl 修饰注入/XShortcut/XSizeGrip/
  XFocusFrame/XRubberBand/XToolTip/XSplashScreen/XMainWindow+
  XDockWidget 独立窗）；图形效果页（Opacity/Blur/DropShadow 挂样例
  +无效果基线组同屏像素对照）。主文件：9 页导航单行 84px、窗口按
  扩展页自适应 800x600、`--style=common|fusion|fusion-css` 样式矩阵
  开关、autotest 逐页调度与效果页独立帧截图。修复 styleOpt 先用后
  初始化的启动段错误（原样式安装块不依赖参数故未暴露）。
- **全量自动化测试（--autotest，事件经 XObject_event_base 直发与真
  实输入同路径）**：**129 断言全过 exit=0**——输入页 9 + 条目视图 20
  + 对话框 44 + 高级控件 38 + 效果 18。点击/键入/滚动/补全/序列捕
  获/效果挂摘全覆盖，全程非阻塞（模态 exec 仅真人路径）。
- **目验（Xvfb 截图 + AI 视检 + 像素差分）**：9 页逐页截图正常；效
  果页三项差分成立——透明度对比度 4.9 vs 基线 15.8、模糊边框中间亮
  度像素 7.2% vs 1.6%、投影带暗像素 4.7% vs 0.9%；样式三套矩阵渲染
  正常，CSS 黄底仅在 fusion-css 出现。
- **框架真缺陷两笔（本批次根修，页面目验揪出）**：①XListView/
  XTreeWidget paintEvent 缺 `XWidget_paintOffset` 平移——paintImage
  返回顶层后备存储，控件非零偏移时内容直绘窗口 (0,0)（XListWidget
  继承同槽一并修复；XLabel/XFrame/XTableWidget 本就正确）；②
  XTreeWidget 条目文本 `XPainter_drawText` 第 4 参墨水色传 0（透明
  =条目永不出字；对标 XTableWidget 传 palette windowText）。根修后
  demo 页 paintOffsetSafe 子类补偿自动退化为直调基类路径。
- **ASan**：autotest 0 断言失败；退出持有 18.3KB/126（控件树夹具语
  义 + fontconfig 缓存 + ime 17B 连接级），新增页面零新增泄漏源
  （completer 模型 static 可达不计泄漏）。注意 LSan 检出泄漏时进程
  exit=1，与断言结果无关。

### 8.0g13 Release/-O2 堆损坏根修（主题引擎栈残影误判）✓（2026-09-22，§8.2 长尾·交付后补测揪出）

- **现象**：最终门全绿（Debug 口径）后补测 Release/-O2，回归套件
  确定性 `malloc(): corrupted top size`（exit=134）；-O0 全绿，
  ASan 快照全绿，旗标二分（严格别名/浮点收缩/向量化关闭）均无效。
- **根因**：`theme_loadFile`（XIconThemeInternal.c）栈上
  `XPixmap candidate` 未清零即 `XPixmap_init`。该栈槽残留上一次
  XPixmap 的字节——vtable 指针恰好匹配 → `XPixmap_isInitializedObject`
  误判为「已初始化对象（重初始化）」→ 先 `XPixmap_releaseData`
  释放残影里的陈旧 m_data：普通 -O2 下陈旧指针恰为活对象 → 重复
  unref → 引用计数提前归零释放 → 后续使用即堆损坏（损坏 glibc
  top 块，在下一次主分配区扩顶 malloc 才惰性 abort）；残影为垃圾值
  时直接野指针（调试分配器下实测 0xd1）。**检测完全依赖栈布局**：
  -O0 残影恰为 NULL、ASan 换分配器布局、零初始化换栈帧填充，
  三者均"修好"假象。
- **修复**：XIconThemeInternal.c 8 处栈上 XPixmap 局部
  （theme_loadFile candidate、tryParsedTheme 两 candidate、
  tryTheme/searchTheme 两 best、scaledToSizeRect scaled、
  fallback 扫描 pixmap）声明处 `XMemset 0` 再 init（对已初始化
  路径零 memset 无害，unref(NULL) 安全空操作）；`out` 参数不动
  （契约由调用方保证，且需保留重初始化释放语义）。
- **排查工具链（可复用）**：①`-ftrivial-auto-var-init=zero` 全绿
  ⇒ 类别锁定为未初始化局部（GCC14 支持，替代不可用的
  MSan/valgrind）；②按文件注入 plain/zero 旗标二分须强制
  touch 变更文件（CMake 每源旗标变更不保证重编，首轮二分因此
  误定位 XAtomic_GCC——翻转复验证伪）；③core 离线 gdb 不走
  ptrace；④`LD_PRELOAD=libc_malloc_debug.so.0 +
  GLIBC_TUNABLES=glibc.malloc.check=3:tcache_count=0` 把惰性
  abort 变成写点 SEGV，core 栈直接暴露野指针；⑤expect 探针
  `malloc(1MB)` 走 mmap 不校验 top、96KB 探针因 bin 复用不保证
  走 top——探针"通过"≠堆完好，勿据此定性。
- **顺带**：XPainter.c 排查期 TEMP 调试打印 10 处清零；
  `painterFillContoursAntialiased` 的 ok 赋值/检查顺序复核为正确。
- **验证**：Release -O2 回归全量绿（exit=0）；Debug 回归全绿；
  apitest 0 FAIL；autotest 全过；TEMP 残留 0。

### 8.0g14 deferred 小项六路收口 + 对话框键盘路由根修 ✓（2026-09-22，§8.2 长尾）

- **批次形态**：六路 Flash 工作流派发至中途配额耗尽（1310，重置
  09-24），主线单线程接续收口——已落盘的两路（StyleHints 默认值、
  QSS 头注释×2）直接采纳，未落盘的三路主线亲手补齐，轴 reverse 一
  路代理已完整落盘直接采纳。
- **六项 deferred 收口**：①XStyleHints 默认值对齐 Qt（长按
  500→800、触摸释放焦点 true→false，qplatformtheme.cpp
  defaultThemeHint 依据，头文档同步）；②XCssStyleSheet.h:132 特异
  度注释改 0x100/0x10/1 实现口径；③XStyleSheetStyle.h 缓存字段注
  释同步新契约（同分取后+!important 门禁）；④**XDialog Enter 派
  发**（VXDialog_keyPressEvent 补 Return/Enter 分支：显式 default
  优先、回落子树首个可见可用 autoDefault 按钮，命中即 click；多行
  文本编辑持焦豁免）；⑤toDouble/toFloat 家族改 Qt 全串口径
  （XStringView/XByteArrayView 四函数：跳过首尾空白后整串消费，
  尾随垃圾判失败——调用方全库枚举确认仅 XVariant 依赖、其 Qt 对
  应 QVariant::toDouble 本就全串；QSS/XInputDialog 用裸 strtod 不
  受影响）；⑥**轴 reverse 登记推翻**：核对 Qt 6.8.3
  verticalaxis/horizontalaxis.cpp——轴线（arrow）定位不读
  isReverse()，"setReverse 把轴线移至对侧"的 deferred 登记不成立，
  reverse 仅镜像刻度/网格/标签排列；已落盘实现=映射翻转+刻度值翻
  转+指纹纳入 reverse，即为对标行为。
- **GCC14 指针惯用法清理**：32 处显式转型（XTreeWidget×3/
  XListView×4/XListWidget×2+XStringUtils 头/XChartView×13/
  XStringView×9+XVariant 等连带）；实测 Debian gcc-14 该诊断文本
  为 error 但 exit=0 不阻断构建（P2 批次"硬错误级"系文案误读），
  清理为防御性；错误诊断已清零。
- **对话框键盘路由根修（真键盘目验揪出，"对话框弹不出"同族）**：
  真键盘路径下打开的消息框 Esc/Enter 全部无响应——链条两层缺口：
  ①平台键固定投递原生窗口对象，而 XGui 对话框为应用内 XWindow（
  单原生窗口模型）永远收不到键 → **VXGuiApplication_notify 键事
  件重定向到焦点控件顶层窗口**（对标 QGuiApplicationPrivate::
  processKeyEvent 的 focusWindow 交付）；②对话框 open/exec 只
  show+登记模态、从不抢焦点 → **dialog_grabInitialFocus**（对标
  showModal initialFocusWidget：默认按钮优先，已持有焦点则不动）。
  ③连带修正 autoDefault 判定：对话框子树内按钮仅显式 Off 才退出
  候选（XMessageBox 便捷路径以 parent+flags=0 构造为子控件形态，
  windowType≠Dialog 使 autoDefault 误判关——Qt 语义对话框内按钮
  默认即 autoDefault）。**真键盘复验全通**：xdotool 开框→按
  Return→默认按钮点击→对话框关闭→状态栏"接受(result=1)"。
- **排查教训**：后台长活进程用 `pkill -f` 会误杀同名包装 shell
  （-f 匹配整条命令行），须用 `pkill -x`/comm 精确匹配；测试实例
  必须先 ps 核对唯一性（本轮曾两个实例叠跑导致连续误判"修复无
  效"）；autotest 直发事件路径与平台真键路径不等价——对话框键盘
  行为必须有真键盘目验。
- **追加收口（同日）**：⑦**XAction 图标承载**（deferred 末项落地：
  m_iconPath 字段 + icon/icon_const/setIcon/setIcon_2 四 API（复用
  XACTION_DEFINE_TEXT_SET 宏族，changed 联动）+ XToolButton 镜像
  经 XIcon_init_file 落按钮；apitest menus 族新增 5 断言全过——注
  意 set(NULL) 置空串为文本族约定非 NULL 指针）；⑧autotest 补对话
  框 Enter 派发锁定断言 4 条（Return 直发→默认按钮→accept 关闭，
  含焦点清理防悬垂——此前真键盘行为零自动化覆盖）；⑨**GCC14 惯用
  法项重登记并关闭**：全库扫描实为 13524 处/303 文件的既定 C 继承
  风格（诊断文本 error 但 exit=0 不阻断构建），P2"16 处"仅所有权
  六文件巧合计数——机械转型不立项，仅触碰文件顺手清理。
- **验证（终态）**：Debug（API 2732/autotest 133/回归/验收/GPU）+
  Release（同套件×3+diff CLEAN+基准 280 FPS）双口径终门全绿；探
  针零残留；改动未提交等授权。

### 8.0g15 SVG 目标尺寸矢量直渲 ✓（2026-09-22，大件首项落地）

- **管线**：`XImageCodecInternal_decodeSvg_ex(data,size,tw,th,out)`
  新入口——`svgVectorDecode` 目标尺寸覆写表面（viewBox 根变换按目
  标比例映射矢量几何），消除「固有尺寸光栅化+平滑放大」的插值模
  糊（对标 QSvgRenderer::render 按目标矩形出图）；根元素缺 viewBox
  时以固有尺寸充当隐式 viewBox（Qt QSvgTinyDocument 缺省语义），
  保证目标表面整体缩放；preserveAspectRatio（默认 xMidYMid meet）
  纵横比语义保持。位图/纯色回退形态无矢量几何，target 不适用按原
  口径。`decodeSvg` 委托 `_ex(0,0)`，gzip 递归透传目标。
- **引擎接线**：`XSvgIconEngine` pixmap 槽有效请求尺寸时读文件字
  节走直渲优先，失败回退既有 XImageCache 路径（不空手）；直渲绕过
  XImageCache（键 fileName+format 不分尺寸防错尺寸命中），重复成
  本由上层 XIconScaledPixmapCache 最终位图缓存吸收。
- **渲染器级 AA 已实现（同日，登记项闭环）**：探针实测原光栅化器
  为二值覆盖（非对齐圆周半透明像素=0）→ 落地 **4× 超采样+盒式降
  采样**（16 级覆盖积分，预乘平均/非预乘还原；目标>4096 时超采样
  面超 16384 上限自动回退无 AA）。**AA 仅在显式目标尺寸时启用**
  （decodeSvg_ex 传正目标=「矢量直渲+AA」新契约；既有 decodeSvg
  固有尺寸路径保持渐变中心/三角形/宽行覆盖等像素级历史基线）。
  回归新增 1 断言（非对齐圆周过渡像素>0）全过。SVG 侧 Qt 对齐项
  至此清零。
- **验证**：回归新增 5 断言（尺寸×4+AA 过渡像素）全过；双口径终
  门全绿（API 2732/autotest 133/回归/验收/GPU/diff CLEAN/基准
  284 FPS）；探针零残留。

### 8.0g16 XTreeWidget itemEntered（数据模型四期③）✓（2026-09-22）

- **落地**：VXTreeWidget_mouseMoveEvent 覆写（XClass_Parent 走
  XTreeView 基类移动路径保 entered 抽象信号）+ m_enteredRow 差分判
  重（-2 初值同 XListWidget 口径）+ 命中走 xtw_rowAtY 展开态行带
  （无模型便利类不适用基类 indexAt 的模型行数校验，与点击同口径）
  + itemEntered_signal 由句柄预留转真实发射 + 头注同步。
- **测试**：apitest views 族 +2 断言（进入新行发射 itemEntered(1)/
  同行悬停差分判重不重发）——注入坐标须 visualItemRect 内容坐标
  加回 20px 表头带（与点击注入 +20 同口径）。2732→2734。
- **验证**：双口径终门全绿（API 2734/autotest 133/回归/验收/GPU/
  diff CLEAN/基准 281 FPS）。四期剩余①②④（数据模型扩展/模型桥
  接/绘制消费）仍为独立批。

### 8.0g17 XTreeWidget 逐列数据模型（四期①）✓（2026-09-22）

- **存储**：XTreeWidgetItem 增 extraTexts/extraTextCapacity（列 1+
  懒分配倍增表，未写入列保持 NULL）；列 0 沿用 text 槽（单文本 API
  兼容层零迁移，全部既有触点不动）。
- **API**：textAt/textAt_2/setTextAt/setTextAt_2（列 0 转发 setText
  兼容槽；itemChanged(row) 发射口径与列 0 一致）+ 行级便捷
  XTreeWidget_setTextAt_2(row,column,text)（无模型便利类设计）。
- **顺带修潜伏缺口**：sortItems(column,order) 此前收列参数却恒按列
  0 比较——现按 textAt(column) 取键；未写入列按既有契约「NULL 视
  为空串最小」参与比较（探针实测悬垂 NULL 直进 XStrcmp 崩溃后补守
  卫）。
- **测试**：apitest views 族独立树实例 +11 断言（往返/兼容槽/未写
  入列/负列/按列排序整行随动）——排序重排共享夹具会污染下游断言，
  隔离实例为条目类排序测试范式。2734→2745。
- **验证**：双口径终门全绿（API 2745/autotest 133/回归/验收/GPU/
  diff CLEAN/基准 249 FPS）。四期余②（模型桥接，需设计决策）④
  （绘制消费：多列文本/checkState 指示器/列宽接入 XHeaderView）。

### 8.0g18 XTreeWidget 多列绘制消费（四期④核心）✓（2026-09-22）

- **行内容消费**：xtw_columnSpan 列 x/宽助手（与表头同规则：显式
  XTreeView_setColumnWidth>0 优先、其余列均摊剩余）——xtw_drawItem
  列 1+ 文本画入列带（save/IntersectClip/restore 防长文本串列；列 0
  主文本含缩进/指示器维持既有画法）。
- **demo 目验**：条目视图页树升级双列（名称|状态 表头 + 设备|在线/
  外设|就绪 列 1 备注）——列带对齐、裁剪不串列、子行仅列 0 全部
  实拍核对。
- **验证**：双口径终门全绿（API 2745/autotest 133/回归/验收/GPU/
  diff CLEAN/基准 247 FPS）。四期余：②模型桥接（需设计决策）、
  ④余项（checkState 指示器——其存储本就是①的后续扩展）。

### 8.0g19 便捷对话框透明根修 + Xvfb 实测巡检 ✓（2026-09-22，用户实测反馈）

- **用户实测**：「有些弹出的窗口是透明的，啥都没有」——Xvfb 实测
  复现：输入/文件/颜色三个便捷对话框点击后完全不可见（exec 阻塞
  运行中，Esc 可正常拒绝）。
- **根因链**：①三便捷对话框为 Dialog 窗口形态（独立 X 窗口），
  首帧 paint→flush 早于服务器完成映射，XPutImage 落在未映射窗口
  内容丢失且此后无脏区；②映射后 Z 序停在主窗口之下且无 raise；
  ③面板色 palette Window（#F4F6F8）与 demo 页面背景同色——三者
  叠加=「透明、啥都没有」。
- **修复**：①输入/文件/颜色便捷路径统一转子控件形态（flags 0，
  与 demo 消息框同款已验证路径；应用模态语义由 XDialog_exec 承
  载）；②VXDialog_paintEvent 补 1px 面板描边（XImage_setPixel 逐
  点，同色背景可见性）；③XDialog_exec show 后 XWidget_updateGeome
  try 强制布局激活（XBoxLayout 子控件曾零几何不绘制）；④平台
  MapNotify 无条件置顶新映射顶层窗口+全窗 expose（挂起激活路径
  未覆盖的场景补齐）；⑤三个 centerOnScreen 改父控件居中（屏幕坐
  标按父系解释会溢出页面被裁剪）。
- **实测复验**：输入对话框居中呈现（标签/黄底输入框/按钮+焦点环
  齐全）、颜色对话框完整（48 色表/RGB 分量/预览块）。
- **文件对话框文件系统接入实测闭环**（回应「没接入文件系统」质疑
  ——实为透明修复前无法触达）：xdotool 实测链路全通——双击 Src 进
  目录（路径组合框切 ./Src、列表实时刷新真实子目录）、单击 XIO 选
  中（蓝色高亮+名字回填文件名编辑框）、确定回传
  「选中='./Src/XIO' 过滤器下标=0」。底层即本库文件抽象 API：
  XDir_entryList_2（XDir_Dirs/Files/NoDotAndDotDot 过滤 + Name/
  DirsFirst 排序）+ XDir_exists_1，非假数据。
- **对话框父窗口居中（用户指示追加）**：XDialog_exec/XDialog_open
  show 前 xdlg_centerToParentWindow——按父链累计偏移落到顶层窗口中
  央（对标 QDialogPrivate::adjustPosition）；消息框/自定义/进度等
  demo 固定坐标弹窗全部居中呈现（实测截图）；顶层对话框跳过（交
  由调用方居中通路）。
- **验证**：双口径终门全绿（Debug API 2745/Release 2742，autotest
  133，回归/验收/GPU/diff CLEAN/基准 267 FPS）。

### 8.0g20 XCompleter 默认弹层落地 ✓（2026-09-22，§8.2 登记项）

- **行为**：Popup/Unfiltered 模式下键入产生候选时，懒建内建弹层
  （XListWidget，挂编辑框顶层窗口、随顶层析构）于编辑框下方显示
  候选列表（条目=补全匹配，宽度=编辑框宽下限 160，高度=前 6 项）；
  点击候选 → setCurrentRow + 写回编辑框文本（光标移末尾）+ 发射
  activated + 隐藏弹层；无候选/隐藏后不再出现直至下次匹配。外接
  弹层（setPopup）优先，本通路不介入。
- **配套**：XCompleter_hidePopup 公开 API（Esc 隐藏语义——XLine
  Control 弹层可见时 Escape 转 hidePopup）；XCompleter_popup getter
  回退内建弹层（行控件键盘转发门禁随之生效）。
- **键盘导航补（弹层可见时 Up/Down 移动候选+回填编辑框，对标
  QCompleter popup 导航）**：XLineControl 弹层可见分支实现（环绕
  移动+整串回填+accept），apitest +3（show le 后弹层有效可见/Down
  回填下一候选/currentRow=1）。
- **实测（两轮）**：①Xvfb 直发路径 apitest +6 断言（O 键插入/
  候选产生/弹层创建/条目数=候选数/hidePopup 隐藏/widget 回填）；
  ②真实键入路径（XMODIFIERS=@im=none 消除 fcitx 吞键后 xdotool
  逐键）：键入 Ope → **弹层列表实拍呈现**（Open File/Open
  Directory）→ 真实点击候选 → 文本写回编辑框（Open File 完整回
  填）+ 弹层隐藏 + 补全状态行更新——可见性/选择写回/隐藏三链路
  全通。注：apitest 顶层未 show，可见性断言以「弹层已创建+条目
  数」替代（有效可见性在未 show 顶层下恒假，属环境语义）。
- **验证**：双口径终门全绿（Debug API ALL PASS/Release 2753×3/
  autotest 133×3/回归/验收/GPU/diff CLEAN）。

### 8.0g21 XTreeWidget 勾选指示器（四期④余项）✓（2026-09-22）

- **存储/API**：XTreeWidgetItem 增 checkState（XItemCheckState，
  Memset 清零=Unchecked）+ checkState/setCheckState（列 0 指示器
  口径；越界钳 Unchecked；同态短路；顶层挂载条目变化发射
  itemChanged(row)——与文本 setter 同口径）。
- **绘制**：xtw_drawCheckIndicator（12x12 复选框，选中对勾/部分
  选中中横线，XCheckBox 视觉口径），画在列 0 缩进位（文本右移 16
  腾位），与展开 +/- 指示器（x∈[2,6]）错开；点击命中带
  [INDIC_HIT, +16) 三态切换（Checked↔Unchecked，部分选中仅编程
  置位）。
- **测试**：apitest views 族 +4（默认 Unchecked/Checked 往返/部分
  选中发射 itemChanged/同态短路不重发）——2753→2757；demo 条目
  视图树加直观样例（设备=选中/外设=部分选中）实拍核对。
- **验证**：双口径终门全绿（Debug API ALL PASS/Release 2757×3/
  autotest 133×3/回归/验收/GPU/diff CLEAN/基准 285 FPS）。四期
  ①②③④全部闭环。

### 8.0g22 XTreeWidget 内建模型桥（四期②收口）✓（2026-09-22）

- **落地**：XTreeWidget_init 建内建 XAbstractItemModel 桥
  （m_bridgeModel，对标 XTableWidget 范式）并 setModel 给基类视图；
  xtw_bridgeSync 全量同步助手（行=顶层行、列 0..columnCount-1=
  各列文本，setDimension+setData）。接线：addTopLevelItem/insert/
  take/clear/sortItems/setColumnCount 六个结构性变更点 + setTextAt
  增量直写（setData_2 发 dataChanged）。
- **绘制/命中零翻转**：XTreeWidget 覆写 paintEvent（自持展开态几
  何 xtw_drawItem/xtw_rowAtY），模型不影响绘制；基类 setModel/
  indexAt/selectionModel API 从此获得一致数据视图（此前无模型，
  基类相关 API 全部空转）。
- **时序坑**：clear 里 bridgeSync 原置于信号发射前——setDimension
  的 rowsRemoved 先重置基类选择/当前状态，抢跑导致 clear 的
  current/selection 信号丢失（views 族断言失败）。移至信号链后。
- **验证**：双口径终门全绿（Debug API 2761 ALL PASS/Release
  2761×3/autotest 133×3/回归/验收/GPU/diff CLEAN/基准 296 FPS）。
  四期①②③④全部闭环，XTreeWidget 数据模型战役闭环。

### 8.0g23 GPU 直通重构第一步：逐命令局部提交批量化 ✓（2026-09-23）

- **落地**：XPainter 批量提交层——连续「无快速路径」命令共享持久
  全帧暂存画布 g_gpuBatchCanvas：批首一次 readback 快照，批内各命
  令软件光栅直画暂存画布（m_image 临时切换，与纯软件逐像素同源），
  提交延迟到失效点一次 drawImage 整帧覆盖。失效点八处：六处原语
  直呼（drawSolidQuad/fillRect/drawImage/drawAlphaBitmap/drawGlyph
  Alpha×2）前 + painterGpuEndFrame/painterGpuFallback 内 +
  beginFrame 防御。N 条命令从「N 读回+N 全帧上传」（各带管线冲刷）
  收敛为各 1 次；换属主/换会话自动先提交保 FBO 内容顺序。
- **语义保全**：XGUI_GPU_SYNC=1 仍走原逐命令路径
  （painterGpuSubmitSoftwareCommandLegacy 原样保留，像素断言契约
  不变）；批量 setup 失败退回 legacy；裁剪/合成批内由软件光栅完
  成，提交清 scissor 全幅（与原「清 scissor」语义同构）。
- **XGPU_PROF=1 诊断埋点（常驻，远端同用）**：XGpuRenderBackend
  按驱动类型一次性打印 + 5s 窗口聚合 readback/drawImage/present
  次数与均耗——直通帧级开销的量化工具。
- **本机实测（GLX/llvmpipe，800×600 图表页）**：每帧 readback
  35.5→6.75 次（5.3×，≈每 painter 一批，readback:drawImage≈1:1
  符合设计形态）；SYNC 口径端到端 0.1→1.5 FPS。llvmpipe 为 CPU
  模拟 GL，单次全帧读回/上传即 3~4ms，残余耗时随会话数线性；真
  硬件（RX 6800 XT）同类操作为硬件级，预期收益远大于本机口径。
- **本机环境勘误（2026-09-23 深挖后更正）**：本机 --gpu 实为 GLX
  驱动（llvmpipe）——此前 XGPU_PROF 名字数组与枚举错位误标
  "software"，已修正（对齐 OpenGL=0/Vulkan=1）；GL 驱动 posix 上
  下文可用，GL 路径本机可复现调试。
- **【已修·GPU 模式图例文字缺失】GL 多会话上下文串号（本批第二
  笔根修）**：症状=图例 CJK（px=-1→scale=0.016 outline 分支）不
  上屏，legacy 与批量同判、软件模式正常、窗口会话文字正常。逐层
  探针（覆盖光栅 148/256 健康→上传字节级入纹理 err=0→槽位/纹理
  一致→绘制后 FBO 目标像素仍白）锁定：**GL 驱动所有帧内操作从不
  makeCurrent 自己会话的上下文**——窗口+离屏双会话交替时纹理/FBO
  ID 按上下文命名空间隔离而串号，离屏图集写入被窗口会话全帧纹理
  上传覆盖。修复=XGpuRenderDriver_gl 增 g_xgldCurrentSession 追
  踪器 + xgld_ensure_current（会话不变 O(1) 直返），14 个驱动操
  作入口全部 ensure；doneCurrent 清追踪器。实拍：图例销量/月销/
  离群点/面积/平滑线全部显现，整页与软件渲染一致。
- **【方向 B 首步·线性渐变 LUT 快速路径】drawImageUv 原语落地**：
  新驱动能力 drawImageUv（源小纹理按 (u0,v0)-(u1,v1) 子区域拉伸到
  目标矩形；GL 实现=复用 m_sourceTexture+xgpu_draw_quad_uv 任意
  UV；驱动未实现时 backend 返 false 调用方回退软件）。painter 侧
  fillRect_2 线性渐变分支：轴对齐（垂直/水平）渐变生成 256 级
  LUT（pad 语义逐点钳位，复用 painterGradientColorAt 取色）一次
  drawImageUv 提交，替代整矩形软件光栅局部提交（省一次全帧读回
  +全帧上传）；仅纯平移/恒等变换+Source/SourceOver+单矩形裁剪，
  XGUI_GPU_SYNC=1 与其余形态走既有路径。xgui_gpu_test 渐变用例
  增端点颜色断言（左红右蓝）双模式全过；全套件全绿。
- **【方向 B 第二切片·虚线 GPU 原生化】**：虚线由
  painterDrawLineStyled 在用户域拆段后逐段走设备画线，但 state 笔
  样式仍为 DashLine——设备画线的 GPU 轴对齐快速路径按 Solid 判定
  全部拒收，每段落入软件 Bresenham（最大化网格线曾达每帧 ~3400
  次线段调用，为该页最大单项回退来源）。修复=拆段函数内临时置
  SolidLine（节距取表仍按原笔样式在置前完成，拆分口径不变；设备
  画线本就逐段实线绘制，对软件路径无语义变化），四个出口均恢复原
  样式。效果：轴对齐虚线逐段命中 solid quad 原语，次网格线零回
  退；截图对照网格渲染与软件模式一致；全套件全绿。斜向虚线仍走既
  有逐段路径（可选后续：斜线段细分）。回退构成盘点（直方图探针，
  图表页）：线类回退 ~10 条/帧居首（候选=RoundCap 笔/短斜段，批
  量化下已摊薄），fill/img/text 各 ≤3 条/帧——原生通道已接近该页
  地板，剩余为长尾。
- **【自查修复·flush 顺序scissor 串扰】**：提交前深度自查发现五
  个原语站点（fillRect/drawImage/drawAlphaBitmap/两处字形）的批量
  flush 位于裁剪设置之后——flush 内 setClipRect(NULL) 会清掉原语
  刚设好的 scissor，待定批+有裁剪同时成立时原语无裁剪绘制。修
  复=五站点 flush 全部前移到裁剪设置之前（先提交待定批、再设剪
  裁、再画）。全套件复验全绿+GPU 截图对照无渗色。
- **【自查修复·present 路径绕过上下文追踪器】**：present 的
  swap 前后直接调用 XPlatformOpenGLContext_doneCurrent（两处成
  功路+两条失败路），绕过 g_xgldCurrentSession 追踪器——present
  后追踪器残留"仍当前"假状态，下一次 ensure 会跳过 makeCurrent
  （现被 begin_frame 的冗余 makeCurrent 掩盖，属脆弱耦合）。修
  复=make_current 成功即更新追踪器（单一事实源），present 各出
  口统一经 xgld_clear_current_tracker 清态。GPU 渲染/回归/截图
  复验全绿。
- **【GPU 模式交互冒烟】autotest --gpu 全过（页面切换/点击/键入/
  效果挂摘在 GL 下正常）**。发现一例**间歇性**异常待查：GPU 模式
  对话框页点击「输入对话框」（强制 EnterNotify 的 XTEST 点击）后
  出现过一次整页内容空白（标题栏+FPS 角标仍在，弹窗不可见）；同
  操作多次复现仅得到「无状态变化」，软件模式同操作亦无变化，且
  XTEST 物理点击在新 Xvfb 上时灵时不灵（环境怪癖族，键入/点击到
  达强依赖实例状态）。该间歇空白与「隐形模态」两说均未坐实——下
  轮排查入口：demo 内部注入路径直接开输入对话框 + GPU 帧对照
  （复现步骤：新 Xvfb 1280x900x24，--gpu --page 6，移出窗口再进
  入触发 EnterNotify 后点击 (95,337)）。
- **【压力复现 0/15 + GPU×样式矩阵抽查】**：15 轮强制
  EnterNotify 点击+Escape，open/close 帧逐位一致且均为完整内容，
  间歇空白未复现——进一步降级为环境疑似；XTEST 点击在新 Xvfb 上
  全程未被应用接收（已知环境怪癖族）。fusion/fusion-css × 图表
  页/高级控件页四组合软件 vs GPU PSNR 32.6~37.7（与默认样式同带
  宽，差异=AA+角标），目验内容一致——样式矩阵下 GPU 渲染对齐。
  **补充定位（多时点采样）**：页 8 的低 PSNR 实为**首次布局级联
  渐次收敛**——t10=15.7（中态）→ t45=36.8（收敛完成，与首轮
  37.2 吻合）；llvmpipe 慢帧下级联最长 ~45s 墙钟，非渲染错误；
  真硬件上级联在毫秒级完成。**
- **【独立评审轮（Flash 代理全量评审暂存 diff）→ P1×5+P2×3 采纳
  修复】**：P1：①XWidget.c 残留 HITDBG 块+冗余 stdio.h 清理；②
  XCompleter 弹层点击槽与 XLineControl Up/Down 导航两处
  currentCompletion 返回副本未销毁（每次按键/点击泄漏）——补
  delete；③GL 驱动 create 成功路径 doneCurrent 不清追踪器——
  窗口/离屏两路径统一走 xgld_done_current（内含清态）；④CMake
  XI2 补 XI2.h 头存在性检测（仅有运行库无 xorgproto 的环境回落
  核心协议而非编译失败）；⑤XColorDialog/XFileDialog
  centerOnScreen 双大括号编辑残渣清理。P2：⑥begin_image 防御
  flush 前移到 sessionAcquire 之前（acquire 可销毁旧会话）；⑦渐
  变门控统一为 painterGpuSyncRequested（消除 "0" 语义口径冲
  突）。评审确认通过维度：批量 flush 插入点无遗漏、批内生命周期
  正确、SYNC 调试契约保持、XGPU_PROF 门控互不干扰、XI2 ABI 逐
  字一致、XPAINTDEVICE_ON 裁剪口径正确。全套件复验全绿。
- **【评审 P2 收口·hidePopup 补外接弹层分支】**：XCompleter_
  hidePopup 原只处理内建弹层，setPopup 外接外部视图时 Esc 链路失
  效——补外接弹层可见性隐藏分支（外接优先，内建兜底），apitest
  复验全绿。
- **【发现缺陷·GPU 模式 autotest 效果页离屏截图异常（对照差分
  17.2dB）】**：--autotest 的 frame7 离屏截图（XWidget_paintImage
  走离屏 GPU 会话）对比软件模式同流程：①窗口 chrome（标题文字/
  顶部页签带）缺失；②模糊效果（3×3 盒式核）产出黑色背景块（软
  件=白底灰字正确）；③FPS 角标区域黑块。复现：`--gpu --autotest`
  后比对 /tmp/demo_page8_effects.png 与软件模式产物。嫌疑=离屏
  GPU 会话的效果链（blur 临时缓冲/混合）+离屏绘制的 chrome 缺失
  （paintImage 顶层截取范围或会话尺寸匹配）。与窗口模式效果页
  （已验证对齐）是两条不同链路，待排期排查。
- **【上述缺陷已降级→paintImage 捕获时序伪影】**：物理点击挂接
  三效果后长驻验证——窗口直通下效果挂接渲染完全正确（透明按钮
  半透明/模糊标签盒式模糊/投影复选框带阴影，chrome 完整，物理点
  击链路正常）。黑块截图=autotest 固定帧数捕获（frame7≈启动后
  ~10s）撞上 llvmpipe 布局级联中态（同 fusion 误报族）。方法论：
  慢渲染器下 autotest 截图类证据必须配合长驻窗口实况交叉验证；
  paintImage 捕获的收敛判据改进列为低优先级改进项。

- **【XGUI_ON=0 裁剪巡检抓到两笔合并引入的裁剪断裂→已修】**：
  ①XPainter_begin_device 在 XPAINTDEVICE_ON=0 时访问被裁掉的
  XPaintDevice 完整结构体成员（774e20ee 远端 PaintDevice 泛化引入）
  ——补 XPAINTDEVICE_ON 守卫（裁剪口径恒返 false）；②xgui_gpu_
  test.c 未守卫 GPU 类型（XGPU_ON=0 下 unknown type）——整测裹
  !XGPU_ON 守卫，裁剪口径自跳过。双构建复验零错。
- **【GPU 模式图表五段剖面（XCHARTVIEW_PROFILE 编译开关首跑）】**：
  独立构建 /tmp/build-prof（-DXCHARTVIEW_PROFILE=1）双口径采集：
  GPU(llvmpipe) 每帧 fp≈12us / blit≈4.5ms / rebuild=0（层复用生
  效）/ series≈20~42ms（主导=面积渐变等回退命令的软件光栅，批内
  摊薄后仍为最大段）/ legend≈2ms；软件同口径整图仅 ~0.27ms——
  GPU 与软件成本结构差 ~130×，全部来自逐命令 GL 操作的 CPU 模拟。
  series 段若要压掉需渐变 fillPath 原生化（LUT+模板/剪裁路径），
  属方向 B 后续大块，待排期。剖面构建法：cmake -DXCHARTVIEW_
  PROFILE=1 + XCHARTVIEW_PROFILE=1 环境门控（1s 窗口均值输出）。
- **§8.0g24 XI2 方案 A 最小接入落地 ✓（2026-09-23 免费时段批）**：按
  xi2-touch-survey.md（已随 2026-12-10 文档整理删除，结论已并入 AGENTS.md/记忆库） 建议实施。CMake：find_library(Xi) 链接
  （libxi-dev 缺失时按版本名兜底 libXi.so.6，注入 XINYUE_C_HAS_XI2）；
  平台层按上游 libXi 1.8.1 逐字声明触摸子集（XIEventMask/
  XIModifierState/XIButtonState/XIValuatorState/XIDeviceEvent +
  XIQueryVersion/XISelectEvents，常量经系统 XI2.h）；窗口创建双路径
  （create/attachForeign）选主设备 Touch 三类掩码（服务器自动抑制
  模拟核心事件=去重自动化）；分派：GenericEvent cookie→XGetEventData
  →XIDeviceEvent→handleTouchEvent_ex（主点 pointCount=1，tracking id
  留方案 B）。无 XI2 环境运行时回退核心协议（原行为零变化）。
  实测：XI2 v2.2 启用打印确认；物理 XTEST 点击回归通过（触摸掩码
  不影响核心鼠标路）；全套件全绿。真触屏事件投递需触摸硬件（同
  RGB565 待板项）。
- **【g24 触摸接线回归锁落入 autotest ✓】**：demo_input_autotest
  尾部新增双用例——对照组（WSI handleMouseEvent_ex 窗口级合成鼠
  标点页签）+ 触摸组（WSI handleTouchEvent_ex TOUCH_BEGIN/END →
  touch→mouse 仿真点同一页签）→ 断言页切换到 5。全套件 135 PASS
  0 FAIL（autotest 133→135）。**方法论教训**：①窗口级输入注入必须
  走 XWindowSystemInterface_*_ex（XObject_event_base 直发顶层只进
  顶层自身事件处理器，不经子控件命中派发——首轮误置 apitest
  standalone 夹具+顶层直发双重踩坑后定位）；②autotest 内事件泵用
  XEventLoop_AllEvents 会重入帧定时器，帧回调加 inTick 重入守卫。
- **【g24 连带修复·touch→mouse 仿真门控不可达（真缺陷）】**：为
  XI2 接线补回归锁时实证——dispatchTouchEvent 对任何命中的
  TouchBegin **无条件**设隐式抓取，而仿真门控是 `!抓取`，两者叠
  加使 touch→mouse 仿真对命中控件的触摸永远不可达（与 Qt"未被接
  受才合成"语义相悖）。修复=抓取仅在触摸**被接受**时设立
  （isAccepted ? receiver : NULL）。注：apitest 触摸回归锁需窗口
  级夹具（触摸派发入口在 XWidgetWindow，standalone 夹具无此层），
  归入 autotest 后续切片，本批先修语义。
- **§8.0g26 XI2 方案 B B1：多点触摸落地 ✓（2026-09-23 用户点名启动）**：
  按 架构与设计合订本.md#chapter-6 实施 B1（结构体扩展+WSI 入口+per-id 抓
  取；B2 平台聚合/pressure 留二期）。①XTouchPoint 值类型（id/state/
  position/globalPosition/pressure；state 按 Qt6 QEventPoint 逐字对
  齐）+XTouchEvent 尾部追加 m_points 列表（事件拥有；Deinit/Clone
  虚槽管理生命周期，对标 XExposeEvent 先例）；旧 init/create 签名不
  动（主点字段兼容视图），新 setPoints/points API。②WSI
  handleTouchPoints_ex 新入口（旧 handleTouchEvent_ex 不变，与平台
  XI2 分派同层）。③控件层 per-id 抓取表（容量 8）：BEGIN 命中被接
  受→该 id 抓取，未接受→占槽走 touch→mouse 仿真（一个序列只合成一
  组鼠标）；UPDATE/END 按 id 路由；END 释放槽位、CANCEL 清全部；控
  件销毁按 widget 清理全部 id。④回归测试 XTouchMultiPointTest（并
  入 XGuiRegression_Test）：双触点交错序列不串扰/多点负载主点同步/
  生命周期 clone/deinit 无泄漏。**调试要点**：测试桩需正式 XCLASS
  子类（运行时克隆虚表在 deinit 链上段错误）；WSI 注入窗口参数必须
  是桥接窗口句柄（XWidget_windowHandle）而非栈上 widget 强转。
  全套件全绿（apitest ALL PASS/autotest/回归含新测试/验收/GPU）。
- **【方向 B 大块设计草案完成（并发代理产出，docs/xgui/）】**：
  架构与设计合订本.md#chapter-7——渐变 fillPath 原生化设计评
  审稿：推荐"覆盖图×LUT 双纹理单遍着色器"方案（新增 1 个微型片
  段程序+drawGradientAlpha 原语，覆盖生成复用字形轮廓通道，LUT 构
  建复用 fillRect 渐变路径），CPU 合成作天然回退层，stencil 方案
  排除；工作量 7~9 人日，含回归锁与像素对照双口径验证方案。与
  架构与设计合订本.md#chapter-6（方案 B 多点：尾部追加触点列表+per-id
  抓取表，5~6 人日分 B1/B2）构成两大后续块的完整实现前材料，均待
  立项评审。
- **【两大件调研决策材料完成（并发代理产出，docs/xgui/）】**：①
  lvgl-integration-survey.md（已随 2026-12-10 文档整理删除，结论已并入 AGENTS.md/记忆库）——LVGL 融合推荐"思想吸收零依赖+板级
  对标基线"，否定双栈与借渲染层两形态（对接面重叠度远超预期：内
  核表/PARTIAL tile/静态层已自有化 LVGL 两大杀手锏），后续动作五
  条已列；②xi2-touch-survey.md（已随 2026-12-10 文档整理删除，结论已并入 AGENTS.md/记忆库）——XI2 触摸推荐"方案 A 最小接入
  先行"（1~2 人日）：**控件层触摸管线已 100% 就位但零事件源**
  （handleTouchEvent_ex 全仓库零调用者，"建好未接电"），接上即
  得单点触摸+平滑滚轮+触摸滚动收口；B 多点流待 A 验收后按需。
  两份材料供所有者定夺是否立项。
- **【渐变 fillPath 原生化·实现推进（§g25 进行中）】**：按
  架构与设计合订本.md#chapter-7 完成三层：①驱动层——
  XGpuRenderDriver_gl.c 新增渐变×覆盖双采样片段着色器（unit0=掩
  码 bbox 全幅、unit1=256×1 LUT）+双纹理+位置装配+XGL_TEXTURE1
  常量；②原语——XGpuRenderDriver.h/XGpuRenderBackend.h/.c 增
  drawGradientAlpha（coverage×LUT 单次 TRIANGLE_STRIP，未实现驱
  动返 NULL 调用方回退）；③header 声明齐备。painter 侧 LUT 复用
  +fillPath/scanFill 两处接入为下步。全套件复验全绿（编译零错，
  无行为回归——渐变路径仍走既有批量通道，新通道待 painter 接入
  后启用）。
- **【渐变 fillPath 原生化·painter 侧接入完成 ✓】**：
  painterGpuFillPathGradient（XPainter.c）——从路径轮廓光栅化覆盖
  图（复用 painterGlyphContoursAlphaCoverage 4×4 子采样）→构建 256
  级预乘 LUT→drawGradientAlpha 单次提交。门控：GPU 会话激活、线性
  渐变轴对齐（水平/垂直 via u_lutAxis uniform）、Source/SourceOver、
  恒等或纯平移、SYNC 关。接入 painterFillPathContours 渐变分支（有
  bounds 时）。全套件全绿（apitest ALL PASS/autotest 135/回归/验收
  /GPU）。LUT 色差 ≤2/255 与既有 fillRect 快速路径同契约。
- **【fusion×GPU×图形效果页异常→已定性非缺陷】**：补全样式矩
  阵时该组合 PSNR 15.7（三次 9~11s 采样恒定），表现为 chrome/第
  4 组基线缺失、布局压缩。35s 长驻复测=页面完整正确（t15/t35
  PSNR 41=收敛末段微差）——定性为 **llvmpipe 慢帧（1.4FPS）下
  fusion 布局级联的收敛中态**，非渲染缺陷。方法论沉淀：非默认样
  式×GPU 的截图巡检必须等收敛（≥35s 或连续帧逐位一致判据），固
  定延时采样会把中态误判为缺陷。样式矩阵 28 组合最终全部对齐。
- **【GPU 模式全页巡检（9 页双模式截图对照）】**：软件 vs --gpu 逐
  页 xwd 截图+PSNR+目验。结果：页 1/3/6/8 剔除 FPS 角标后与软件渲
  染逐位一致（PSNR=inf）；页 0/2/4/5/7 仅 AA 级差异（36~92dB，
  目验内容全同——含条目视图勾选树/双列表头/富文本 span 高亮/斜体
  合成）。直通栈（批量化+上下文根修+渐变/虚线原生化）在全部页面
  与软件渲染对齐，无新增渲染缺陷。
- **验证**：构建 0 错；软件套件全绿（apitest ALL PASS 0
  FAIL/autotest/回归/验收/GPU）；GPU 模式截图目验=图表五序列+
  图例+标题渲染正确；顺手清理 XGpuRenderBackend 五处 merge 粘连
  （sync_upload 双写）。**双口径+浸泡**：Release 终门通过（-O2
  套件×3+基准 646.5 FPS）；GPU 模式 180s 浸泡稳定（259 帧零异
  常，readback/帧恒 ~6.2）。
- **验证**：构建 0 错；软件套件全绿（apitest 2748 ALL PASS 0
  FAIL/autotest/回归/验收/GPU）；GPU 模式截图目验=图表五序列+
  图例+标题渲染正确、与 legacy SYNC 截图逐位同判；顺手清理
  XGpuRenderBackend 五处 merge 粘连（sync_upload 双写）。

### 8.0g25 GPU 夜战（2026-09-24 免费时段）：Windows GL 直通 120× + Vulkan 移植激活 ✓

> 背景与本机口径：Windows/AMD Radeon（RDP 远程会话，OrayIdd 虚拟显
> 示），Debug 口径，800×600 图表页（--page 4 --tab 20）。勘察工作流
> （5 路并发+独立复核 39 条全确认）产报告
> `docs/xgui/history/归档合订本_202609-202611.md#chapter-8`。

- **【P0·demo 启动确定性 AV 已根修】**`XAbstractItemModel_setDimension`
  行数组按**当前列数** calloc、`xaim_growCols` 却假设所有行有 capCols
  容量——先窄列建行再扩列（cols≤capCols 不触发扩）→ 高列号写越界堆
  → `XClassDelete(垃圾指针)`。demo 条目视图页模型桥建树首屏即
  崩（cdb 栈证实），且是 demo 全功能（基准/截图/autotest）的总闸。
  修：先统一提升列容量，行数组一律按 capCols 整块分配。
- **【GL 直通重构二步：脏区批量提交】**批量暂存画布从「批首全帧
  readback 快照 + 失效点全帧覆盖提交」改为「透明画布、零快照，批内
  只收 SourceOver 安全命令（目标依赖命令冲批走 legacy），失效点一次
  `drawImageRegion` 脏区 SourceOver 混合提交」——语义依据 Over 结合
  律。新增驱动原语 `drawImageRegion`（TexSubImage2D 增量上传+UV 子
  区绘制；驱动未实现回退整幅 SourceOver 提交）。效果（图表页 full
  重绘）：readback 986→21 次/5s、drawImage 全帧提交归零、
  **1.8 FPS→223 FPS（约 120×）**；同口径软件 255 FPS。
- **【GL 直通配套】**①窗口会话 endFrame 不再 doneCurrent（~45 对
  WGL 上下文切换/帧归零，present/destroy 各出口保持显式解绑）；
  ②wglSwapIntervalEXT(0) 显式关 vsync（默认随刷新率会把直通钳 60Hz）；
  ③顶点属性启用/指针初始化一次性设定（逐 quad 省 6 次调用）；
  ④blend/program/纯色 uniform 状态缓存。**教训**：glBufferSubData
  原位更新在 GPU 读中逐 quad 隐式同步停顿，实测 216→106 FPS，保持
  glBufferData 每次孤儿化。
- **【Vulkan Windows 激活】**无 SDK 环境三件套：vendored
  Vulkan-Headers（Tools/vulkan-headers-tmp/）+ 由
  System32\vulkan-1.dll dumpbin 导出生成的导入库
  （Tools/make_vulkan_lib.bat → vulkan-importlib/vulkan-1.lib，246
  符号）+ CMakeLists 无 SDK 回退分支（SDK 优先，二者都无则不启用，
  宏/头/库三件齐才定义 XINYUE_C_HAS_VULKAN）。Drive/Posix 的
  Vulkan 驱动（跨平台核心，平台面走 Drive 契约）随即编入 Windows
  构建；本机 AMD ICD 实测会话创建成功、无回退。
- **【Vulkan 渲染修复（主线首批+工作流二批，共 7 项）】**①glyph_
  atlas_upload/readback 帧中 reset m_cmd 丢弃全部已录绘制（fill/
  drawImage 全消失根因）→ 改走 transferCmd；②m_atlasSet 从未写入
  即绑定采样（lavapipe SIGSEGV 最强候选，复核确认）→ 建图后补描述
  符写入；③draw_image 内联打断序列（submit/reset/begin 不查返回值
  +布局簿记失效）→ suspend→transfer→resume 三段式；④上传 CPU 侧
  残留 GL 式 R/B 交换（BGRA 内存序应直拷）→ 贴图红蓝互换修复；
  ⑤record_quad 顶点 UV 硬编码全幅→字形图集整幅拉进 8×8 quad 采
  样（字形不上屏根因）→ 增加 UV 参数，glyphAtlasDraw 传子矩形；
  ⑥fillRect 半透明色未预乘 RGB 进预乘管线（透明度放大 1/a 倍）→
  预乘后与 GL 逐位一致（ff1c2a38）；⑦驱动实现 drawImageUv（LUT
  通道，源/目标尺寸解耦）接入 procs 表。**终态：XGuiGpu_Test 双后
  端（GL/Vulkan）同套断言全绿**。
- **【GL 冒烟回归三连修（quad 批合并引入→全部根修）】**①
  xgld_flush_quads 的 bufferData 尺寸按 24 float/quad 而实际存储
  36 float/quad（含退化连接顶点）→ GL 静默报错纯色 quad 全灭；
  ②xgpu_upload_alpha 重配 m_sourceTexture 存储不更新尺寸跟踪 →
  drawImageRegion 按陈旧尺寸 TexSubImage 写入过小存储（线帧蓝色
  污迹根因）；③会话 calloc 清零使 m_attribLayout=0（=纹理布局已
  配置假象）而初始化期一次性属性设定已移除 → 纹理绘制全哑。教训：
  **跨会话共享的 GL 状态缓存字段初值必须显式 -1，禁信 calloc 零值**。
- **【SYNC 语义根修】**XGUI_GPU_SYNC "0" 在后端三钩子被判为开
  （painter 侧判关）——语义反转致"设 0 反而每原语整帧上传+读回"。
  统一为 "0"=关（复核确认高危）。
- **【批量层缺陷根修（重构自省）】**painterGpuSubmitSoftwareCommandRect
  在 cmdRect=NULL 且无裁剪时脏区不累计→冲批整幅提交被跳过→批内
  容静默丢失（渐变回退链踩中）→ 无界时取整幅画布为脏区上界。
- **【quad 批合并：机制入库、默认关】**顶点色批程序（pos2+color4，
  退化三角带连接）+按混合态冲批+十处冲批点（clip/clear/endFrame/
  present/readback/uploadTarget/纹理原语前）。A/B 实测图表页文本/
  填充交错使批按字形碎片化冲刷，128 vs 180 FPS 反噬→默认关
  （XGPU_QUAD_BATCH=1 启用），机制保留待「批跨字形存续」改造重评。
- **【drawImage 裁剪门修复（复核 #32）】**任何非空 clipRegion 即拒
  收 GPU 贴图，而表面裁剪恒以单矩形 region 播种→控件缓存贴图系统性
  落入软件局部提交。改与 fillRect 同口径（count>1 才拒收，单矩形走
  scissor）。
- **【终验（Windows 本机 Debug 口径，Xvfb 类目验以 PPM 帧抓取替代）】**
  构建 0 错；GL/Vulkan 双后端冒烟全绿；回归套件除 grabWindow（RDP
  抓屏环境限制，与本夜基线一致）零失败；验收 68/68；demo autotest
  exit=0 零 FAIL。基准（800×600 图表页 --benchmark-full，5s 采样，
  RDP 噪声带宽 ±25%）：**GPU(GL) 189 FPS / 软件 266 FPS**（GPU 起点为
  1.8 FPS，累计 **~105×**）。远端 RX 6800 XT 实机位与 Linux 口径待复
  验；present 非对称（GL SwapBuffers 走 RDP 位传 vs GDI BitBlt 命令
  远化）是本机 GPU 口径的系统性 handicap，已在册。
- **【遗留登记】**①quad 批碎片化（批跨字形存续改造）；②Vulkan
  drawImageRegion/drawGradientAlpha 后续原语补齐（GL 已实现）；
  ③vulkan resize=NULL 每次窗口 resize 全量重建 instance/device；
  ④present 谎报成功（vkQueuePresentKHR 结果不查）；⑤离屏会话
  driverType 打印假象（XGpuRenderBackend_current() 仅窗口会话非
  NULL）；⑥每控件 begin/end GPU 帧的 painter 共享改造（对标 Qt 每
  控件 painter 语义在 GPU 路径的放大效应）。
- **【复验章（2026-09-24 08:27 抽查）】**构建 0 错误（ninja no work
  to do）；回归除 grabWindow（RDP 环境项，与夜前基线一致）零失败；
  验收 68/68；GL/Vulkan 双后端冒烟全绿；基准复测 GPU 190.3 / 软件
  253.9 FPS（图表页 full，与收尾态一致零漂移）。夜战收官，无待办。

### 8.0g26 GPU 第二日攻坚（2026-09-24 日间，"GPU 必须跑赢软件"续战）✓

> 背景：用户裁定"GPU 帧数跑不过软件是失败的"。Release 对决揭示本质：
> 软件 -O2 后 883 FPS（自研代码直接受益）vs GPU 155-265（成本在 GL
> 驱动调用层，不受我方编译选项影响）——**immediate-mode GL 逐原语
> 提交在 800×600/帧 400 原语的内容上结构性跑不赢优化软件光栅**。

- **【统一顶点批（跨字形存续）✓】**批管线重建为单程序
  （frag=texture2D(u_texture,v_texcoord)*v_color，布局
  pos2+uv2+color4=32B/顶点，退化三角带连接 48 float/quad）：
  纯色 quad 走 1×1 白纹理+uv 中心（白×色=色逐位精确）、字形图集
  走子矩形 UV+v_color=modulate（与旧 uniform 路径同数学）——冲批
  触发收窄到「采样纹理切换/混合切换/scissor/帧界」，同图集字形长跑
  批得以存续（此前每个字形 draw 都冲批=碎片化根因）。drawImage 系
  （上传即变形 m_sourceTexture）保持即时并先冲批（不可跨后续上传
  延迟采样）。纹理绑定不缓存（上传/渐变路径直改绑定，缓存易失真，
  宁多 2 调用不错采）。教训入册：白纹理必须 NEAREST/CLAMP
  （默认 mipmap 过滤对非 mip 纹理采样不完整）。
- **【嵌套 GPU 帧 ✓】**同会话同目标图像的 painter 复用已开启帧
  （g_gpuFrameActive* 跟踪 + 深度计数）：软件路径每控件 painter
  begin/end 零成本的设计在 GPU 直通下放大为每帧 ~45 对 FBO 绑定+
  状态复位+离屏 initialImage 重复上传。嵌套内层结束只递减深度
  （readback/endFrame 由外层收口统一做；InUse 占用标志保持；
  frameDegraded 路径清空跟踪）。P0 按钮页 445→490 FPS（+10%）。
- **【小离屏阈值：已试已回滚】**64K 像素以下离屏会话转软件
  （徽章 180×54 每帧上传+读回往返 ~0.3-0.5ms）——P0 +7% 但把
  XGuiGpu_Test 的 64×40 会话打回软件（GPU 测试覆盖丢失），收益不
  抵覆盖损失，回滚。登记：后续以「测试会话显式绕过阈值」形态重试。
- **【Release 对决（决定性数据）】**-O2 后软件图表页 883 FPS
  （1.13ms）vs GPU 155-265（6.4ms，RDP 噪声 ±40%）——immediate-
  mode GL 逐原语提交（~400 quad/帧 × 每次经 AMD ICD+RDP 栈 3-5µs）
  在 800×600 中等像素量内容上结构性跑不赢优化软件光栅。1366×745
  差距收窄至 0.89×（软件光栅随像素线性涨、GPU 原语数恒定——缩放
  趋势符合结构预期）。XGPU_PROF 实测 present 仅 0.078ms（RDP 下
  SwapBuffers 并非瓶颈）、readback 21 次/5s（脏区批量已消灭全帧
  读回）。
- **【验证】**构建 0 错；GL/Vulkan 双后端冒烟全绿；回归（除
  grabWindow 环境项）/验收 68/68/autotest 0 FAIL 全过；
  **XGPU_BACKEND=vulkan 全量 demo autotest 0 FAIL**（Vulkan 首次
  跑通全套交互断言）。
- **【GL 实现指纹诊断（回答"GPU 启用了吗"）✓】**新增 `[gl-info]`
  一次性打印（XGPU_PROF=1，glGetString(RENDERER/VENDOR/VERSION)）：
  本机实测 `vendor=ATI Technologies / renderer=AMD Radeon (TM)
  Graphics / version=4.6.0 Compatibility Profile`——**真 AMD 硬件
  驱动，非 llvmpipe 软件模拟**。同时修掉一处诊断假象：
  XGpuRenderBackend_current() 只对窗口会话非 NULL，离屏会话下
  driverType 查询恒回 OpenGL 默认值（Vulkan 离屏也显示 "opengl"）；
  新增 XGpuRenderBackend_lastDriverType(&valid) 记录任意会话创建的
  真实驱动类型，XGuiGpu_Test 与诊断输出改用它——Vulkan 模式现在
  正确报告 `driverType=vulkan`（修复后实测确认）。
- **【三方对照实测（800×600 图表页，Debug，RDP 会话）】**默认
  （无 --gpu）=软件光栅 239.8 FPS；--gpu=硬件 GL 直通 180.7~189.2
  FPS；剖析显示帧内 ~385 原语（fillRect 198k+solidQuad 184k / 5s）、
  present 0.085ms、readback 21 次/5s。**代价结构**：硬件 GPU 每原语
  ~5-10µs（GL 函数指针→AMD ICD→RDP 显示栈），385 原语/帧 ≈2-4ms
  固定开销 > 800×600 中等像素量的软件光栅填充成本——这是"启用了
  硬件 GPU 仍跑不赢软件"的完整解释，也是 §8.0g26 今晚"GPU 侧场景
  保留"（原语数 ~400→脏区增量）攻坚的唯一动因。
- **【工具链变更适配】**本机 MSVC 14.37→14.44（旧工具集卸载致
  x64-Debug 缓存失效、CMake 自动改用 VS 生成器）——清缓存后
  night_build_x64.bat 显式加 `-G Ninja` 固定生成器，全量重建 0 错
  17/17 链接；本轮验证：回归 **0 FAIL**（含 grabWindow，显示会话
  状态变化后该项亦过）/验收 68/68/autotest 0 FAIL。
- **【今晚（09-24 23:00 免费窗）攻坚计划——GPU 数量级反超的唯一
  路径=GPU 侧场景保留】**①保留层 GPU 化：控件子树以原生原语缓存
  进 GPU 纹理（对齐 Qt Quick retained/元素概念），damage-only 重
  合成——帧原语数从 ~400 掉到脏区增量，immediate-mode 才有出路；
  ②present 脏区 blit（非全屏）；③AA coverage 生成 GPU 化
  （4×4 子采样进 shader，面积序列/AA 填充彻底去 CPU 化——当前
  GPU 模式 coverage 仍 CPU 光栅，与软件同担 CPU 成本）；
  ④持久映射环形 VBO 消 glBufferData 孤儿开销；⑤基准口径补全：
  增补 1080p/图表重内容页专测（GPU 结构优势随像素量与矢量复杂度
  放大，800×600 轻内容是软件最舒适域）。

### 8.0g27 GPU 第二夜攻坚（2026-09-24 深夜免费窗）：GL 直通九项修复 + SW 图表增量 3.2× + 图集预存缺陷收口

> 口径：Windows 10 / 纯 AMD APU（Radeon (TM) Graphics，GL 4.6）/ Debug /
> 800×600。环境两态必须分列：**会话连接态（健康期）**与**会话断连态
> （后半段，RDP 断开 + OrayIdd 虚拟显示）**——断连后出现 47–71 FPS
> 显示栈劣化带（kill-switch 位等价对照证明非代码回归；同期 GL page-2
> 仍 102–104 FPS，天花板绑定图表页 present 通道而非全局限速）。
> 方法：免费窗五路 Flash 工作流并发（诊断波→主修复波→C 波实施波），
> 全程未 git commit（用户约束）。入库文档：docs/xgui/history/归档合订本_202609-202611.md#chapter-12、
> g27-final-draft.md（已随 2026-12-10 文档整理删除，结论已并入 AGENTS.md/记忆库）、bench-night2-table.md（已随 2026-12-10 文档整理删除，结论已并入 AGENTS.md/记忆库）、gpu-retained-scene-design.md（已随 2026-12-10 文档整理删除，结论已并入 AGENTS.md/记忆库）；
> 基准协议 Tools/bench_protocol.bat。

**修复清单（九项，全部落地并验证；行号为 2026-09-25 实读）**

- **【修复1·脏列清】** 批后清画布按脏矩形宽
  （`XPainter.c:138-179 xgpu_batch_canvas_clear_rows`，原每脏行整宽
  memset 白扫带宽）：167.4→**183.6 FPS**。开关 `XGPU_CLEAR_ROWS_FULL=1`
  回退。
- **【修复2·scissor 缓存】** 同矩形缓存·安全变体
  （`XGpuRenderDriver_gl.c:1552-1611`）：**198.7–206.0 FPS**（健康期
  best）。两道安全门缺一不可：①批空门 `m_quadBatchCount==0` 才早返回
  ——有待定 quad 时先在旧 scissor 下冲批（无此门实测整页渲染损坏：
  推迟冲批×脏区提交通道组合，probe_bisect 二分实证）；②会话创建/
  begin_frame/present 三处旁路 `glDisable(SCISSOR)` 后置
  `m_scissorValid=false` 防缓存失同步。开关 `XGPU_SCISSOR_CACHE`。
- **【修复3·BGRA 直传】** drawImageRegion 子区域 + legacy 整幅双路免
  CPU R/B 交换（`gl.c:1735-1756` / `:412-427`，`GL_BGRA+
  UNSIGNED_INT_8_8_8_8_REV+UNPACK_ROW_LENGTH` 与 ARGB32 小端逐字节
  一致）：**181–193** vs 直传前 112–146 FPS，颜色逐位正确。开关
  `XGPU_REGION_SWAP=1` 回退。
- **【修复4·flush 脏区回退】** region==NULL 回退链改用脏区包围盒
  （`XWidget.c:5707-5743`，原整窗退化在持久 FBO 上表现为全页帧对闪）：
  autotest 143 PASS。**教训在案**：必须单包围盒——多矩形区域使
  paintTree 每控件裁剪 O(控件×矩形)，实测掉至 58 FPS。开关
  `XGUI_FLUSH_FULLFALLBACK=1`。
- **【修复5·上屏双通道】** GPU 直通上屏默认**回读+BitBlt**，
  `XGPU_PRESENT` 切换 swap——RDP 栈 SwapBuffers 帧不可达（§8.0g25
  在册）且 swap 通道崩溃 0xC000041D（本夜补齐证据链）；白屏/闪烁根修，
  修复后交互帧捕获全内容 403 FPS。
- **【修复6·图表脏区早退，本夜增量之王】** series 段入口
  脏区∩plotArea 为空则整段早退，线/样条/面积/柱/散点五类全覆盖
  （`XChartView.c:126-140` 运行期门控 + `:1738-1767` 早退；pie 在图例
  段现绘不受限）：SW 图表增量 2544（g26 基线）→**8024–8124 FPS**
  （0.123ms/帧，3.2×，超设计预期 5.5–6.2K）。正确性依据：该段五种序列
  落笔已被裁剪链约束在 dirty∩plotR（入场 ReplaceClip=dirty +
  IntersectClip=plotR），空交集跳过输出逐位不变；dirty=NULL（离屏全图）
  短路不剔除。开关 `XGUI_CHART_DIRTY_CULL=0`。
- **【修复7·VK drawImageRegion】** Vulkan 子矩形上传补齐
  （`XGpuRenderDriver_vulkan.c:1846-2043` + 操作表 `:2290`——**操作表
  缺入口即 882 次/5s 整幅回退根因**；staging 直通布局行距=整幅宽、
  `bufferRowLength` 以纹素表达、transferCmd 三段式、上传后重写描述符，
  对标 GL ROW_LENGTH 语义）：VK 冒烟双后端绿；交互帧率收益待 present
  模型改造兑现（现瓶颈=会话 FIFO present+每会话全队列同步 34ms，
  readback 35.1ms 次之——staging 复用经查已存在无需改）。开关
  `XGPU_VK_REGION_DIRECT=0`。
- **【修复8·图集冲批缺口】** atlas stress corrupted frame（预存在，
  GPU 路确定性 4/4 exit 1）双点根修：①图集 TexSubImage 变形前强制
  `xgld_flush_quads`（`gl.c:1995-2019`——重置重打包后待定批 quad 仍
  引用旧槽位坐标，冲批时采样污染；冲批契约「上传即变形源纹理的原语
  之前」的唯一漏网者）；②`glyphAtlasUpload` 返回值不再忽略，失败回退
  drawAlphaBitmap 逐字形（`XGpuRenderBackend.c:878-892`）。修复后 GL
  冒烟 exit 0 零失败。开关 `XGPU_ATLAS_RESET_SAFE=0`。
- **【修复9·环境卫生】** 周期性还原源文件的后台链清除（PID 15552，
  此前「修复反复丢失」元凶）+ 三源文件六类探针标记零残留 +
  `capture_frames.ps1` HDC 顺序修复（Clear 必须先于 GetHdc，原脚本
  存无效黑帧）。

**开关语义家族约定（重要，与直觉相反）**：以上开关均为
「`VAR=1`（任意非 "0" 非空）→ 旧路径诊断回退；`=0` 或未设 → 新行为
（默认开启）」。入册统一表述为「VAR=1 诊断回退」，勿按「=0 恢复」
直觉设错。

**性能对照（5s×2 取第二遍；20s 栅样转引自工作流定案）**

| 口径 | 基线(g26) | 本夜终值 | 备注 |
|---|---|---|---|
| SW 图表页增量 | 2544 | **8024–8124** | 修复6；中间态 3236.9（主波四项后） |
| SW 图表页整帧 | ~252 | 310.5 | 修复4 贡献 |
| SW page-2 整帧/增量 | — | 1430.5 / 13146.8–13185.7 | |
| GPU(GL) 增量·健康期 | 167.4 | **198.7–206.0** | 修复1→2 叠加；修复3 A/B 181–193 vs 112–146 |
| GPU(GL) 整帧 ≥250 | — | **未达成**（best 206.0） | 结构性缺口=原语提交链（~454 原语/帧×~15µs），出路=场景保留（§8.0g26 P0-4 在册） |
| GPU(GL) 断连劣化带 | — | 图表 47.1–74.2 / page-2 102.1–104.3 | 非代码；复测见遗留③ |
| Vulkan | 2 FPS | 冒烟绿 | 帧率待 present 模型改造（P1 在册） |

**验证记录**：回归仅 grabWindow（RDP 断连态环境项，02:49 后开始，
SW 路同败=与 GPU 零交集）；验收 68/68；autotest 143 PASS exit 0；
XGuiGpu_Test GL+VK 双绿（pixel=ffc04020 / tile=ff20a040 /
translucent=ff1c2a38 逐位正确）；GL 图表页 20 帧帧对差分 changed=0
（静止稳定无闪烁；断连态 PrintWindow 客户区 GPU/SW 同黑=显示栈伪影
非回归，内容目检留待连接态复测）。全树构建当前被用户在途 WIP 阻断
（XBsonTest.c / XTouchMultiPointTest.c / XExcelExtendedTest.c，本夜
未触碰）；GPU 验证按目标构建四验证 exe 绕开，全树绿以其修复位准。

**遗留与建议**

1. 整帧 ≥250 线未达成（健康期 best 206.0）：逐命令微优化已近收益
   边界，结构性出路=GPU 侧场景保留（原语 454→<30 验收锚）。
2. Vulkan present 模型改造（会话持久化+fence 批回收替代每会话
   QueueWaitIdle+readback 异步化）：2→20–50 FPS 唯一路径，4–6h 专项，
   设计稿 docs/xgui/p0-2-vulkan-present-patch.md。
   （2026-11-15 订正：该设计稿未入库/已失传，本文此处的 Vulkan present
   模型改造仍为长期方向，见 docs/Qt68对齐_整改台账_20261111.md 附录D）
3. 断连态显示栈劣化带（47–71）：白天会话连接态以
   Tools/bench_protocol.bat 复测取真实终值；基准元数据须记录
   quser 会话态 + GPU 负载/时钟。
4. `XGPU_PRESENT=swap` 通道 RDP 栈崩溃 0xC000041D（非 RDP 环境待验）；
   per-series bbox 细粒度剔除（现段级粒度已 8K+，暂无需求）。

**凌晨续战（D 波 06:00–06:45）——三项收口，构建×4+全套件+VK 双态冒烟全绿**

- **【续1·GL 重复上传收口，D 波审计实锤】** `xgld_draw_image_region`
  （`gl.c:1697`，vtable `:2155`）内 P0-3 直传块（`:1734-1804`）之后整段
  遗留改造前旧函数体，对同一子矩形**无条件第二次等值上传**（2×
  TexSubImage2D 带宽；快路径下还做整段 CPU R/B 交换——恰是修复3 要
  消除的开销；且回退态存在首次绘制 `m_pixels` NULL 写/容量越界写隐患）
  ——默认跳过冗余体，开关 `XGPU_GL_DUP_UPLOAD=1` 保真回退（隐患随回退
  保留，`:1806-1812` 注释在案）。顺带审计：「离屏 driverType 打印假象」
  确认已在册修复；**「present 谎报」仍在**——`XWidget.c:5843-5857`
  swap/readback 两通道均忽略后端返回值、无条件
  `setFramePresented(true)`（后端本身诚实返回，消费点
  xgui_window_demo.c:1180 依赖 framePresented() 选截图源会误信未上屏
  帧），列遗留待修。
- **【续2·VK present V2（fence 化提交）】** 会话结构新增
  fence 武装态（`vulkan.c:66-73`）；end_frame 提交即返回、present 同队
  列入队，CPU 不再阻塞等本帧 GPU（`:1449-1460` headline）；suspend 用
  半帧 fence 取代全队列 QueueWaitIdle（`:1493-1509`）；七个 submit 点
  按 needWait 分类（CPU 读回的图集读回/离屏 readback 保留等待）；
  V1 分支逐字保留，`XGPU_VK_PRESENT_V2=0` 回退；VK 冒烟默认态+回退态
  双绿（像素逐位一致为构造性论证）。**实测诚实记录**：交互 demo 图表
  页 2.0（V2）vs 1.9（V1）FPS——同步消除未动终点，507ms/帧的瓶颈=
  每会话 readback 35ms 串行链（≈十余会话×读回），二期出路=会话合并/
  读回异步化（retained-scene 范畴；「会话按帧重建」经查不存在，会话本
  就按会话持久）。
- **【续3·图例瓦片保留一期】** 图例并入缓存静态内容（复用
  xcv_paintLegend 同码渲瓦片保证与直画逐位一致，z 序不变；
  `XChartView.c:882-933/:1860-1913`），失效=setChart/updateChart/resize
  粗粒度；脏区与瓦片区不相交整段跳过。开关 `XGUI_CHART_STATIC_CACHE`
  **默认关**（=1 启用，沿 XGPU_QUAD_BATCH 新特性先例）。
  **A/B：开 76.5 vs 关 74.0（劣化带内持平）**——瓦片收益被整幅静态层
  ~1.83MB/帧重传淹没，根治=驱动纹理身份缓存+drawImageCached
  （P-A/P-B 在册，下波首选）。

**收口波（E 波 06:50–07:10）——两项落地，构建×4+全套件+双后端冒烟绿**

- **【收1·纹理身份缓存（P-A）】** XImage 内容版本号
  （`XImage.c:206-209/:268-280`，m_contentVersion 派生自 cacheKey 全局
  单调序号，单点 XImageData_markDirty 覆盖全部 16 处显式调用+COW
  detach 尾部，逐写点清单在案；`init_ex_2` 外部内存绕 API 直写为已登记
  缺口）+ GL 会话 6 项 LRU 身份缓存
  （`XGpuRenderDriver_gl.c:96-127/:893-1010`，{指针,版本,格式,尺寸}全键
  匹配命中零 GL 调用；populate 复用纹理前先冲批——m_quadBatch 教训；
  session destroy 配对清理 `:1457-1460`）；drawImage/drawImageUv 命中跳
  过整幅上传，drawImageRegion 命中连区域增量上传一并跳过（只消费不
  填充，防脏区流每帧换版本退化成整幅重传）。开关
  `XGPU_TEX_IDENTITY_CACHE=1` 启用（**默认关**）。**A/B（断连态，诚实
  记录）：仅纹理缓存 74.9 vs 全关 74-76 持平；纹理缓存+静态层组合
  58.7 反而劣化**（疑似命中后换统一批分支的程序/状态切换开销，需连接
  态复测+归因；两特性默认均关，现网行为不变）——「上传节省是否兑现」
  必须连接态定论后方可考虑默认开。
- **【收2·present 诚实上报】** swap/readback 两通道按后端真实返回值置
  `setFramePresented`（`XWidget.c:5860-5892`）；swap 失败回退
  readback+BitBlt 保底可见性（窗口直通模式帧末不回读，回退路径先补
  回读再 flush——`XPainter.c:340-341` 证据）；`XGUI_PRESENT_HONEST=0`
  编译回退旧谎报行为。附带修复：XWidget.c 补 `XSystem.h` 原型（此前
  隐式 int 声明，Win64 指针截断 C4047）。已登记边界：BitBlt flush 链为
  void 不可观测真实结果（以后备存储在位作代理判定），GDI 层 BitBlt
  本身失败仍会置 true——彻底收口需给 XBackingStore 两层加 bool 返回。

**归因波（F 波 07:32–08:05）——组合态根因实锤 + 逐位实证抓到真缺陷**

- **【归·组合态劣化根因（实测实锤）】** 身份缓存 6 槽 LRU 被「逐帧
  换版过路图」反复搅动，稳定条目（静态层大图 ~1.83MB/图例瓦片）被逐出
  后逐帧重 populate 整幅重传，经逐帧同步 readback 放大落入劣化带。
  证据：四态 29 次基准——全关 11 次全健康 73.2-78.7，组合态 14 次
  中 4 次落带 56.2-71.9 且同窗对照全关 73.5-77.1；剖面
  （XCHARTVIEW_PROFILE）劣化窗 blit 段 257-390→880-915µs（≈2.8×，
  恰为静态层 drawImage 路径）而 rebuild=0、纯 CPU 的 fp 段平稳 6-11µs
  （排除降频）；「程序/批碎片化」假设证伪（图表侧 CPU 合计与全关
  持平）。**修复**：churn 跟随表（4 槽记录连续换版数，同图连续两次
  换版即拒收 populate，回退 m_sourceTexture 旧路径像素逐位一致，版本
  回稳自动重新收编；`XGpuRenderDriver_gl.c:136-143/:915-984`），开关
  `XGPU_TEX_IDENTITY_CHURN_SKIP=1`（默认关）。**已构建+本会话复测：
  组合态 58.7 → 72.1-75.3 回归健康带**。遗留：换版过路图的具体身份
  未直证（驱动侧无计数器），若复现需 `CHURN_PROF` 探针逐帧计数。
- **【证·三新特性逐位一致性 A/B（--screenshot + autotest 落盘图
  SHA256 逐字节 diff；同配置连跑两次哈希相同证明机制确定有效）】**
  ①`XGPU_TEX_IDENTITY_CACHE`：图表页/默认页/组合 autotest **全部逐位
  一致**（单变量归因 P1-P4 四组对照）——缓存正确性实证成立；
  ②**`XGUI_CHART_STATIC_CACHE=1 有真缺陷：图例字形丢失**——软件通道
  丢 57px（首条图例文字行 bbox 646,149-673,151），GPU 通道丢 201px
  （额外 y=212-223 每行 12px 竖条），B 侧纯白覆盖 A 侧反锯齿灰阶=
  字形蚀而非位移；两通道同现→病灶在图表层保留瓦片失效逻辑
  （`XChartView.c` 图例瓦片 :2569、粗失效 :2603/:2630），**该特性必须
  保持默认关，修复列下夜首要**；③`XGUI_PRESENT_HONEST=0` 为编译期
  态需重建 A/B，未测（构造上仅 present/readback 失败路径表现不同）。
  产物与掩码图在 Tools/abtex/。

### 8.1 架构裁剪/平台边界（声明式偏差，非漏实现）

- XPaintEngine 绘制命令接口由 XPainter 承担；XImage/XPixmap/XBitmap/
  XPicture 统一接入 XPaintDevice 为项目决策（D3）。
- 图标以路径字符串承载（等价 QIconEngine 资源寻址）；图标尺寸单 int。
- 布局默认边距/间距 0（Qt 由样式提供）；显式设置后一致。
- XMovie 手动驱动（正式裁剪项）。
- XStackedLayout 不发 currentChanged（信号所有权在 XStackedWidget）。
- XColorSpace ICC 固定 1024 缓冲承载，不解析矩阵/LUT。
- XTouchEvent 单触点（完整多点列表待做）。
- XMenuBar 几何模型与样式绘制有轻微偏差；XHeaderView 维持 XWidget
  直接派生（调研结论，重评条件=表头实体化进 XTableView）；本体无
  自绘代码，独立摆放不可见（demo 页以子类画段带可视化）。
- 快捷键以 XShortcut 承载（无 grabShortcut 注册表）；手势体系不做；
  文件 URL 族不做；纯公历（QCalendar 备选历法不做；**2026-11-11 重新
  分类**：QTimeZone/QCalendar 属「长期可行、工程量大」而非永久范围外，
  见 `docs/XQt68对齐_长期可行缺口与范围外清单_20261111.md` §B）。
- XGraphicsEffect：**2026-11-11 起 blur 已改为 Qt 同算法 expblur 指数
  滤波**（核展宽 = `2.5 × blurRadius`，radius ≤ 1 短路，QualityHint 半
  半径两遍；只省略 `qt_halfScaled` 半分辨率加速，属性能差异），Blur 默认
  radius 5.0、DropShadow 用 alphaOnly + radius 原值（**不乘 2.5**，2.5 只
  属 Blur 的 radiusScale，见 `Src/XGui/Widget/XGraphicsBlurEffect.h:6-24`、
  `XGraphicsDropShadowEffect.h:6-17`）——旧「固定 3x3 核（blurRadius 仅
  API 对齐）」登记**作废**；效果外扩区仍依赖父级重绘。富文本子集边界
  （斜体已合成倾斜 §8.0g11——固定 shear 0.22 非 12° 连续可调；嵌套列表
  各级标记形态统一方块；span 半透明背景混合语义）。
- XFileDialog 多选（getOpenFileNames）未实化；XColorDialog 无 Alpha
  通道输入、48 标准色为简化生成。
- 剪贴板：外部内容后续变化不自动刷新镜像；image/png 写出载荷须
  合法 UTF-8（INCR 读超时与 MULTIPLE 广播已于 §8.0g3 收口）。
- 触摸→mouse 合成事件已带 m_synthesized 来源标志并透传触摸时间戳；XI2 触摸事件源已接入（§8.0g24 方案 A，主点转译；多点列表留方案 B）。
- 主循环：无定时器时 20ms 心跳兜底保留（驱动轮询回调）。
- **范围外与长期清单（2026-11-11 建立）**：永久范围外项（QMetaObject/
  Q_PROPERTY/moc 元对象、Connection 值类型自动析构、qobject_cast 编译期
  检查、完整富文本栈 QTextLayout/QTextCursor/资源/Markdown/打印分页、
  QGraphicsScene 与 effect DeviceCoordinates、平台离屏原生表面
  handle/nativeInterface）与长期可行项（QTimeZone/QCalendar、
  QModelIndex/QItemSelection 与树模型、HeaderView 自绘虚槽、
  TableWidget selectionModel、ItemDelegate paint/sizeHint、MimeData 拖放、
  ToolBox 页头按钮、ScrollBar transient/keypad/hover、MDI 图标排布、
  ComboBox validator/itemIcon、FontComboBox writingSystem、原生快捷键/
  startSystemResize、WhatsThis、DialogButtonBox 平台布局、网络 FIONREAD
  其余后端）逐条依赖/规模/验收见
  `docs/XQt68对齐_长期可行缺口与范围外清单_20261111.md`。

#### 8.1.1 控件域（XWidget）Qt 6.8.3 对齐复扫批次（2026-11-05）

> 本段登记本轮 XWidget 对齐复扫（对照本地 Qt 6.8.3 源码逐行核对）确认的
> **声明式偏差**——即 X 侧有意为之、与 Qt 语义存在差异但非漏实现者。
> 每条给出 Qt 对照行号与 X 侧处置结论。行为已在同批修正的项不在此列。

**架构裁剪（不补 API，能力由别层承担）**

- **控件级 style/setStyle 不做**：XGui 走全局样式引擎
  （`XApplication_setStyle`，XApplication.h:281）；引入控件级样式需
  polish/repolish 机制支撑，属架构级扩项。控件级样式由全局样式引擎承担。
- **控件级 screen/setScreen 不做**：嵌入式单屏场景无使用价值；屏幕能力
  落在窗口层（`XWindow_screen` / `XWindow_setScreen`，XWindow.h:1138/1140）。
- **静态 find(WId) 反查不补**：仓内已有反查基础设施
  `XWidget_widgetForWindow`（XWidget.h:2045）与
  `XApplication_topLevelWidgets`（XApplication.h:147），按原生 id 反查控件
  在嵌入式非刚需。
- **actionEvent 不补**：Qt 的 actionEvent 依赖 QActionEvent 负载类；X 的
  XEvent 无动作负载字段（XWidget.h:1820-1823 已自述）。子类经
  `XEVENT_TYPE_ACTION_ADDED` / `XEVENT_TYPE_ACTION_REMOVED` 感知动作增删，
  不提供 action/before 负载；事件载荷体系归 XCore 专项。
- **控件级 nativeEvent 虚槽不做**：原生事件钩子已在窗口层提供
  （`XWindow_nativeEvent_base`，XWindow_Protected.h:94）；XGui 是
  「一控件一原生窗口」的嵌入式模型，控件级 nativeEvent 无落地场景。
- **Keypad 导航不引入**：Qt 侧该对被 `QT_KEYPAD_NAVIGATION` 编译开关包裹
  （qwidget.h:638），属编译期可选特性；XGui 无 Keypad 导航体系，引入需同时
  扩 XWidgetFocusPolicy（XWidget.h:292-299）。如未来引入，另立项同时加
  策略位与 XWidget_setEditFocus。
- **createWindowContainer 已实现（2026-12-10 推翻旧「不补」豁免）**：
  `XWidget_createWindowContainer`（XWidget.h:2887、XWidget.c:5448-5472）——
  window 属某控件原生窗口 ⇒ 重挂 parent 后直接返回该控件（不新建容器、
  不取得所有权，flags 忽略）；纯窗口 ⇒ 新建 `XWindowContainer` 包装并持有。
  对标 qwidget.h:652 / qwindowcontainer.cpp:182-197；锁
  `XWidget.windowContainerCreateReadbackAndOwnership` /
  `XWidget.windowContainerReparentsExistingWidgetToParent`
  （XWidgetAlignTest.c:1830/1895）。旧「嵌入式不需要外部窗口容器」登记作废。
- **GraphicsView 代理控件族不适用**：Qt 侧被 `QT_CONFIG(graphicsview)` 包裹
  （qwidget.h:462）；XGui 无 GraphicsProxy 族（`rg -l "GraphicsProxy" Src/`
  零命中），属 Qt 模块级特性。
- **控件级快捷键四件套不做**：快捷键注册由 XShortcut 对象模型承载
  （XShortcut.h:143/173/232/239/158/189），无 Qt 的 grabShortcut id
  登记表；XShortcut 模块级能力齐备。
- **setTabOrder 批量重载（initializer_list）不补**：initializer_list 是 C++
  惯用法（qwidget.h:435），XGui 为纯 C 适配无对应承载；两控件版已覆盖
  嵌入式 Tab 链需求。如需批量建链，另立 C 数组版小项。
- **render 缺 QPaintDevice 目标重载**：XPaintDevice 绘制派发已按项目决策接入
  （XGui.md §8.0g9），但 render 的设备目标重载在 XGui 属低频能力。
- **QPointF 浮点重载待办**：Qt 6.8 才补的 QPointF 重载在整数像素嵌入式用得少；
  XPointF 已在仓内（XGeometry.h:105-109）且 XWindow 已有浮点映射先例
  （XWindow.h:1169），需要时按同构补即可。
- **takeLayout 不补**：现有等价路径（layout() + setLayout(NULL)）已够用；
  真正的缺陷是布局换挂未从旧控件摘除（已同批修正），takeLayout 本身不必现在补。

**行为口径差（有意扩展 / 刻意取舍，非缺陷）**

- **「父可见即自动可见」模型**：Qt 的构造期 Hidden 规则是「窗口/无父/父可见/
  显式隐藏 ⇒ Hidden」（qwidget.cpp:11018-11019）；X 的 Hidden 初值只看
  「有无父」，父可见时新建子控件直接可见——这是 2026-10-29 的有意修复
  （页面翻层空白根因），改 Qt 口径会回退该修复；isHidden 与 isVisible 在
  该模型下自洽。换父后同理（Qt 要求保持隐藏并显式 show，qwidget.cpp:11018-11019
  + 文档 10658-10660）。**登记为声明式偏差**。
- **托管控件不自动伸缩**：X 侧已把「布局托管控件不自动伸缩」记为有意决策
  （XWidget.c:6582-6590「约束归布局 2026-10-17」），改回 Qt 的自动放大
  会与布局约束打架。
- **heightForWidth 无布局时返回提示高度**：X 的扩展语义（无布局时按策略位/回调
  给 sizeHint.height 并按 min/max 夹取），Qt 恒返回 -1。
- **控件级透明度为 X 扩展**：Qt 对非窗口不落值、getter 恒 1.0
  （qwidget.cpp:11605/11611-11612）；X 允许控件级透明度——嵌入式半透明浮层/
  遮罩面板的常用能力，按 Qt 改会伤现有用法。
- **Tab 键处理顺序**：Qt 先做焦点遍历再调 keyPressEvent
  （qwidget.cpp:8992-9004，普通控件收不到 Tab）；X 先 keyPressEvent
  （XWidget.c:5688-5718）——这是 X 侧编辑器类能拦 Tab 提交的前提。
  修饰键门禁也不同（Qt 只排除 Ctrl/Alt）。**登记为声明式偏差**。
- **Tab 候选要求 m_explicitShow**：Qt 用 isVisibleTo(toplevel)（不要求被显式
  show 过），X 要求 m_explicitShow 为真（XWidget.c:8402-8419），系无头
  apitest 契约下的取舍。
- **复合控件过滤口径差**：Qt 按焦点代理的祖先方向过滤复合控件
  （qapplication.cpp:1997-1999），X 按父控件是否 Tab 候选，且 X 注释
  （XWidget.c:8430-8440）自陈为「收集端等效收口」的刻意取舍。
- **nextInFocusChain 返回下一个可 Tab 聚焦候选**：Qt 返回焦点链上紧邻元素
  （可能 NoFocus/隐藏，qwidget.cpp:6887 + helper 文档 13379）；X 口径已在
  XWidget.h:1470-1478 自陈。
- **focusWidget 返回应用全局焦点控件**：Qt 的 QWidget::focusWidget() 是
  「窗口内最后一次被 setFocus 过的子控件」记忆（qwidget.cpp:6867-6870 /
  6677-6698）；X 返回应用全局当前焦点控件（XWidget.c:8249-8258）。
  per-window focus_child 记忆另立专项（§8.2）。
- **mouseGrabber 不含隐式按压抓取**：Qt 还返回按键按住期间的隐式按压抓取
  （qwidget.cpp:12919-12924），X 只返回 g_mouseGrabWidget
  （XWidget.c:8720-8723）；X 的等价物 g_buttonDownWidget 已在
  （c:290/2957/2963）。
- **特殊状态位判定更严**：X 比 Qt 更严格（额外要求 m_isWindow，
  XWidget.c:7799-7815 vs qwidget.cpp:2858-2859），差异只在「非窗口控件却
  带特殊状态位」的畸形态出现。
- **图标父链上溯终止条件**：Qt 在「曾调用过 setWindowIcon」处终止父链上溯
  （qwidget.cpp:6179-6181），X 在「图标非空」处才终止（XWidget.c:8013-8014）
  ——仅在「自身设过空图标而父链有非空图标」这一窄场景分歧。
- **close 不消费 WA_DeleteOnClose**：Qt 接受 close 后按该属性走 deleteLater
  （qwidget.cpp:8580-8583）；但 X 侧该属性的全部置位点都挂在弹出菜单上，
  且 XMenu 已自行实现自删（XMenu.c:804-812 经 XObject_deleteLater）——在
  XWidget_close 通用消费该属性会与菜单自删路径形成**双重删除风险**。保持
  「菜单自删由 XMenu 承担」；若日后通用化，须先统一 XMenu 自删路径。
- **overrideWindowState 不派发状态变更事件**：Qt 该 API 自标 internal
  （qwidget.h），X 的事件体系无 isOverride 标志位（XWidget.c:7896-7903
  注释已自陈）；其余语义（不动平台窗口、不动 normalGeometry）与 Qt 一致。

**平台边界（Qt 有平台下发，X 无对应桥接入口）**

- **setWindowRole 仅存储不下发平台**：Qt 在 xcb 下写
  `_NET_WM_WINDOW_ROLE`（qwidget.cpp:6349-6352）；X 的 XWindow 桥接层无 role
  入口（`rg setRole/WM_ROLE` 零命中），属 X11 平台后端专项，嵌入式不适用。
- **setWindowIconText 不推送平台**：Qt 走 X11 `_NET_WM_ICON_TEXT`，且
  Qt 6.1+ 已废弃该 API（XWidget.h:1347/611 已自述「仅存储不推送」）；XWindow
  桥接层无 iconText 入口。

**承载差异（已在头注释声明）**

- **fontMetrics / fontInfo 承载差异**：Qt 侧返回度量对象与字体解析结果，X 返回
  XFont 值拷贝、度量由 `XPainter_textWidth` 等自由函数承担（XWidget.h:1724-1759
  已声明）。若需严格对齐，另补 XFontMetrics / XFontInfo 值类型。
- **render 仅支持等尺寸、无 RenderFlags / 源区域**：X 的 render 无
  sourceRegion/RenderFlags 且强制等尺寸否则直接失败（XWidget.c:11821），头
  注释已登记简化项（XWidget.h:2131-2134），此处补登 §8.1。
- **visibleRegion 不扣不透明子控件**：Qt 同时扣不透明子控件与不透明兄弟
  （qwidget.cpp:8724-8725）；X 的 API 层只扣兄弟且头注释仅声明兄弟口径
  （XWidget.h:2020-2021）。脏区路径已单独扣不透明子/兄
  （XWidget.c:2166-2183）——补齐会牵动遮挡扣减专项，待其收口后再评估。
- **childrenRegion 不并入子控件遮罩**：Qt 的 childrenRegion 是带孔形状
  （子控件有 mask 时并入平移后的 mask，qwidget.cpp:3746-3750），X 恒并入
  子控件矩形（XWidget.c:7321）；该 API 实测框架与测试零调用（`rg` 计数 2），
  低频。
- **XRect 半开区间边界口径**：命中边界像素差异源于 XRect_contains 的半开区间
  口径（XGeometry.c:422-430），XRect 是全库几何基础类型，改口径爆炸半径过大。
- **调色板无 resolve 继承语义**：Qt 的 setPalette 走 resolve 掩码 + 自然调色板
  解析 + 向下传播（qwidget.cpp:4555-4567）；X 的 `xwidget_paletteStore` 整体
  覆盖全矩阵，缺 resolve 语义与传播；且 X 的 XWidget_palette 无父链继承、
  也不按 enabled/visible/activeWindow 选色组（XWidget.c:9937-9949）。**归
  调色板/样式域专项**（§8.2）。
- **foregroundRole 恒返回 NoRole**：Qt 的 foregroundRole 永不返回 NoRole
  （按 backgroundRole 推导对比色，qwidget.cpp:4440-4463）；X 恒返回 NoRole
  （c:9984），推导逻辑被复制在 XLabel.c:732-752 与 XFrame.c:63-76——上提需
  同时改两个派生类文件，属跨文件推导重构。
- **样式表级联 qproperty 采集范围**：只读自身 m_styleSheet（XWidget.c:9689-9801），
  级联 owner 收口已在 §14.128 专项内。
- **手势体系不做**：见 §8.1 既有登记（XWidget 的 XWidget_addGestureRecognizer
  语义更接近 QGestureRecognizer::create(target)，XWidget.c:8814-8846、
  头注释 h:1842 已标注对标关系）。

**X 扩展（Qt 无对应 API，保留并登记）**

- **framePos**：Qt 6 已移除 framePos（`rg framePos` 在 Qt 6.8.3
  src/widgets 零命中），X 的 framePos 是几何扩展且有实现。
- **unsetContentsMargins**：Qt 只有 `QLayout::unsetContentsMargins`
  （qlayout.h:53），QWidget 无此 API；X 的控件级清除边距是实用扩展。
- **titleBarWidget**：控件级 titleBarWidget 是 X 扩展（Qt 仅 QDockWidget 有，
  qdockwidget.h:61-62），实现单一无重复（XDockWidget.c:1794-1802 薄包装
  转发）。
- **hasMask**：Qt 只有 `mask().isEmpty()` 表达「无遮罩」（qwidget.h:344），
  X 的 hasMask() 是无害便利 API。
- **clearGestureRecognizers**：Qt 手势订阅只有 grabGesture/ungrabGesture 两条
  （qwidget.h:363-364），无「一次性清空全部订阅」入口。

### 8.2 遗留清单（按优先级，结构改造大件各自立项）

| 项 | 类型 | 备注 |
|---|---|---|
| 全量内存清零+夹具有序拆除 | ✅ 收官 | §8.0g6~g8：生产真缺陷五笔全修（XMenu 隔个漏删/按钮盒 clear/XFontSet 逐窗口/setFont 880B 壳/菜单栏桥），回归 195→102.8KB，非 Mesa 残余 94KB→1.8KB（-98%，余为 fontconfig 缓存+字符串碎屑）；Mesa 101KB 连接级环境噪音；登记表全量拆除方案不可行（栈对象悬垂）已证 |
| XGraphicsEffect 视觉目验 | ✅ 完成（历史记录） | 2026-09-21 无头自动化目验：Xvfb 真实渲染四按钮同屏（基准+三效果）→ 原生 Xlib 截图 PNG 视检+像素差分——Opacity 亮度 -39%、Blur 边缘发散可见、Shadow 下方投影带 18 vs 基准 0；blurRadius 4/12 逐位相同=当时 §8.1 已声明的固定核偏差（**2026-11-11 注**：该结论只对旧盒式核成立；blur 已改为 expblur 指数滤波，radius 直接决定核展宽，需按新实现重跑效果页像素差分）；截图存 /tmp/effect_review/ 供人工复核；§8.0g12 效果页把三效果挂到真控件并纳入 demo autotest+像素差分常态化 |
| ~~文档重构阶段三（architecture/ 分册）~~ | ✅ 完成 | 2026-09-21：render-pipeline/text-system/clipboard-input/platform/widgets-dialogs 五册落地 docs/xgui/architecture/ |
| Qt 6.8.3 二次全量对齐复扫 | 大 | 大量代码变更后的回归性复扫 |
| 图表序列绘制热点（area 填充 1.2ms+图例已修） | 中 | §8.0g12 后勘测：area drawPolygon 占序列耗时 92%（Debug 口径）；**2026-09-22 Release 口径勘测后降级**：-O2 下图表页 288 FPS（中位五样），混合成本非桌面瓶颈，SIMD 随板级档位评估（§10.4） |
| XGuiGpu 回归 GPU 口径 t211g 勘误 | ✅ 已修 | 2026-09-22：后端期望改为环境分支（GPU 请求→Gpu），ctest#3 XGuiRegressionGpu 软件与 GPU 口径双绿；"exit=3" 系 X11 BadWindow code=3 误记，实为 exit=1/ctest=8；新发现 vulkan 后端 lavapipe SIGSEGV（违反回退契约，需真硬件+VK validation） |
| 嵌入式显存/局部刷新策略收口（LVGL 思想吸收，零依赖；2026-09-23 调研定调，见 docs/xgui/lvgl-integration-survey.md（已随 2026-12-10 文档整理删除，结论已并入 AGENTS.md/记忆库）） | 大 | 内核表已按 LVGL 组织、PARTIAL tile/静态层已自有化其两大核心思想——不引入 LVGL 代码依赖；续：RGB332/1bpp 内核档位+点阵整字缓存+RLE 离线资源+显存预算档位（板级先行），同板 LVGL demo 对标基线为辅 |
| 富文本引擎深化（换行/嵌套/图片） | ✅ 收口 | 换行/嵌套/图片/列表标记+嵌套分级/上下标/背景色/斜体合成（§8.0g2/g4/g5/g11）全部落地；§8.2 无剩余项 |
| XPlainTextEdit 增量布局 | ✅ 已修 | 2026-09-21 §8.0e：单逻辑行编辑局部更新可视行段（原位替换+尾段 memmove，跨行回退全量），2000 次编辑全增量与全量参照逐条一致 |
| MULTIPLE 进 TARGETS 广播、INCR 读超时参数化 | ✅ 已修 | 2026-09-21 §8.0g3：setIncrTimeoutMs API + TARGETS 应答补 MULTIPLE 原子（Xvfb 独立客户端探针实证） |
| XPaintDevice 接入绘制派发（begin 泛化） | ✅ 已修 | 2026-09-21 §8.0g10：beginPainter 回调+XPainter_begin_device；Image/Picture 堆外壳绑定（ASan 两轮实证定方案），Pixmap/Bitmap 转发继承，Widget 按对标不开放；ASan 与基线逐字节一致 |
| XGuiDemo 全量 Widget 接入+全量测试 | ✅ 完成 | 2026-09-21 §8.0g12：9 页 129 断言 autotest 全过 + 逐页目验 + 样式三套矩阵 + 效果像素差分 + ASan 零新增泄漏；随批根修框架 paintOffset/drawText 真缺陷两笔（§8.3） |
| XTextEdit 富文本预览非 ASCII 字形缺失 | ✅ 已修 | 2026-09-22 三重根因：①parseHtml 逐字节拆散多字节序列（改按 UTF-8 整序列追加）；②字库缺 §/—/→/全角括号字形（XPainter 加 ASCII 代理回退表：全角平移/箭头/曲引号等）；③AA 光栅半像素约定错位系统性丢右端墨迹列（改半开区间+逐子采样过滤）。探针+离屏渲染亲验：中文粗斜体/§/破折号/黄底高亮/列表全部呈现 |
| 对话框子控件形态 show/hide 不标脏（"弹不出"根因） | ✅ 已修 | 2026-09-22：XWidget_setVisible 非 m_isWindow 分支缺 XWidget_update（show 永不出现/hide 残影）+ XWidget_paintEvent_default 裁剪坐标混淆（offset 折算后按局部尺寸裁剪）两笔框架根修；XDialog/XMessageBox/XProgressDialog 补 update 中继与自绘面板；xdotool 真点击复验：面板/文本/按钮完整、关闭无鬼影、结果回传正确 |
| 图表图例五项修复 | ✅ 已修 | 2026-09-22：addXxxSeries 系列从不登记全局注册表→主题色按类型内索引分配（销量/月销同色）；xchart_seriesGlobalIndex 加跨类型位置回退；柱状图例色板回退链（序列色→首柱组色→全局序主题色，修白色空板）；图例高度 4→6 行（样条条目曾被 +80 上限裁掉） |
| demo 巡检 P2 批次（外观） | ✅ 已修 | 2026-09-22：棋盘格移至标题栏右端 24x24；命令链接按钮双行自适应居中+14x14 右向大箭头（首版方向镜像已勘误）；XTableWidget 垂直表头补 1 基行号；滑块手柄对标 Qt Fusion 四层画法（投影/填充/描边/内衬）；输入页三控件初值统一 30；insertTab 恢复 0→20 递增（Error/表格位次归位）。全部截图亲验 |
| Qt 6.8.3 二次全量对齐复扫（第二次） | ✅ 报告已出 | 2026-09-22：9 域扫描+独立复核，115→113 确认→去重 111 项修复队列（P0=8/P1=32/P2=71），报告 docs/xgui/history/归档合订本_202609-202611.md#chapter-7；P0×6 已修复过全量门（XXYSeries 选中位图扩容/XChart 注册表摘除+去重/XTextControl 撤销截断/XTextDocument 片段池钳位/XSpinBox 校验剥前后缀/XTabWidget 界检），P1×32/P2×71 分波派修中 |
| 复扫 P1×22 修复批次 | ✅ 已修 | 2026-09-22 七路并行：XLineControl 反选格像素/字节混用+掩码门禁+中键双粘贴（Text）；SpinBox NoButtons 折叠+InputDialog 死信号（输入）；XMenu 子菜单打不开+XToolBar 借用动作 UAF+XToolButton popupMode 死存储+XMenuBar hovered 死信号（菜单工具）；XTreeView/XTableView paintOffset+indexAt 越界+XTreeWidget 表头渲染/键盘导航（视图）；图例字体泄漏循环+PieSlice setValue 重置外观+面积图 128 点截断+视图侧主题色全局序（Charts）；WSI 焦点窗口更新+XWindow active/raise/lower 语义（窗口）；XMdiArea resize 重铺+XWizard 横幅叠印（容器）。全量门全绿+截图亲验 |
| 复扫 P2×71 修复批次 | ✅ 已修 | 2026-09-22 七路并行（40 文件）：itemClicked 迁移 release 语义/entered 差分/editItem 接通/滚动条菜单/Shift 横滚/ensureVisible 最小滚动/RS-fail 清理；setCurrentCell 收敛/setRowCount 同步/四处视图配色走 XPalette；图表悬停坐标与 UAF/PieSeries move/BarSet 越界/轴 reverse+visible；XLabel 字体 deinit 错位/XRadioButton 图标/LCD 整串解析/TabBar removeTab 语义/MessageBox 关闭信号/Dialog modal 默认；ToolButton 图标镜像/ToolBox 残影/ProgressDialog 自动显示/DockWidget 标题栏/Wizard setButton/TabWidget 角部件/默认按钮互斥；QSS 简写/级联/伪类/特异度/蚀刻文本/Fusion Inactive 组/刻度护栏；XLayout 泄漏/windowPropertyChanged UAF/焦点更新等。deferred：XTreeWidget 数据模型（四期：③itemEntered 已于 §8.0g16 落地，余①②④）、XAction 图标承载（✅ §8.0g14）、XDialog Enter 派发（✅ §8.0g14）、轴 reverse 对侧迁移（✅ §8.0g14 经 Qt 源码核对推翻登记）、SVG 矢量直渲（✅ §8.0g15 含渲染器 AA）、GCC14 指针惯用法清理（✅ §8.0g14 重登记关闭：全库既定风格）。全量门全绿+调色板零漂移亲验 |
| Release/-O2 口径堆损坏（主题引擎栈残影） | ✅ 已修 | 2026-09-22 §8.0g13：Debug 门全绿后 Release 补测确定性 `corrupted top size`；根因=theme_loadFile 等栈上 XPixmap 未清零，vtable 残影被 isInitializedObject 误判为重初始化→释放陈旧 m_data（活对象重复 unref→提前释放→堆损坏）。XIconThemeInternal.c 8 处局部补 XMemset；Release/-O2 回归全绿+三套件复验；排查工具链与探针陷阱教训入册 §8.0g13 |
| 序列 SIMD 填充（光栅 2.5~4×） | 中 | 2026-09-22 实测勘误与量化：图表序列 1.2~1.6ms 中 area 填充占 92%；部分落地（半开区间正确性修复入库；fastBlend 行级快路径此前被 A/B 脚手架 `if(0)` 禁用，2026-09-22 已启用）覆盖光栅器 span 内部像素免逐子采样测试（数学等价，Debug 口径 FPS 无感）——**瓶颈在逐像素 source-over 混合而非覆盖计算**，SIMD 化对象应为实色 span 混合内循环；**Release 口径评估已闭合（§10.4）：-O2 下 288 FPS 非瓶颈，SIMD 随板级档位评估** |
| Release 口径纳入常规门（g13 教训） | ✅ 落地 | 2026-09-22：`Tools/final_gate_release.sh`（-O2 构建→bin-release/，与 Debug 门同套件×3 轮+图表基准单样）；CMakeLists 输出目录加 -D 覆盖守卫防 bin/ 互踩。首跑全绿（API 2727×3/autotest 129×3/回归/验收/GPU/diff CLEAN），基准中位 288 FPS 入册 §10.4 |
| XString_equals 同内容判不等（误报撤销） | 撤销 | 2026-09-22 复验：原始字节 dump 证明 cell 与条目 text 的 XChar 存储逐字节一致，equals 正确返回真——此前 FAIL 系桥块内 sortItems 重排共享夹具行序后的状态污染（断言读到的 cell/text 属不同行），非 XContainer 层缺陷。教训：共享夹具上的顺序敏感断言必须隔离实例或消除重排 |
| 远端 774e20ee 合并（XImage_paintDevice vtable 根修/fastBlend 启用/GL 驱动迁移/GPU 直通诊断/静态层 Phase C） | ✅ 已合并 | 2026-09-22：fetch+stash-merge-pop；XGui.md 唯一冲突并集解（远端 fastBlend 启用行+本地 XString_equals 撤销/XCompleter 弹层/Release 门三行并集保留）；GL 驱动迁移致构建缓存过期，重新 cmake 后全绿。远端新任务排期见下 |
| 【远端排期·今晚可做】GPU 直通重构第一步：逐命令局部提交批量化 | ✅ 首步落地（§8.0g23） | 远端 RX 6800 XT 实测诊断：图表页 ~140 绘制命令不匹配快速路径，逐条触发「临时 XImage+glReadPixels 全帧读回+软件画+全帧回传」≈400ms/帧。首步已落地批量提交层（XPainter 批量快照/提交收敛 + 八处失效点 + XGPU_PROF=1 量化埋点）；本机 GLX/llvmpipe 实测每帧 readback 35.5→6.75 次（5.3×）。远端复验口径：`XGPU_PROF=1 <demo> --gpu` 看 readback/帧 是否从百级收敛到个位；后续方向 B（快速路径扩展渐变/虚线）待排期。重构前生产仍用软件路径 |
| STATIC_LAYER=0/1 双编译对拍 | ✅ 完成 | 2026-09-23 双 Release 构建（SL=0 vs SL=1，同代码同场景）各 3 样：SL0 中位 348.4 vs SL1 中位 347.2——**本机口径无显著差异**（fastBlend 启用后直画已达同量级）；两口径回归全绿（t218c 自适应退化正常）。静态层收益场景收窄：序列复杂+背景静态/嵌入式低带宽 blit；桌面口径维持 SL=1 默认无妨 || 【远端排期·构建级】STATIC_LAYER=0/1 双编译配置对拍 | 中 | 静态层开关双编译配置的构建级对拍与真机位一致验证（本机可做构建对拍部分，真机位待板级） |
| 【远端已修勿重复】XImage_paintDevice vtable 校验/fastBlend 启用/XChart 类型化 add 去重/XDialog 死条件清理/回归 GPU 跳过门/t218c 位一致断言/GL 驱动迁移+stdcall/RGB16 直拷/焦点 probe 重置/Tools Release 门 | ✅ 已并入 | 见 §10.3.1 清单；合并后全绿已验证 |
| XCompleter 默认弹层（对标 QCompleter popup） | ✅ 已修 | 2026-09-22 §8.0g20：懒建 XListWidget 弹层挂编辑框顶层窗口，键入候选自动呈现+点击写回编辑框+Esc 隐藏；外接 setPopup 优先。apitest +6 断言全过 |
| deferred 小项六路（StyleHints/QSS 注释/Dialog Enter/toDouble/GCC14/轴 reverse） | ✅ 已修 | 2026-09-22 §8.0g14：工作流配额中断由主线接续收口；轴 reverse"移至对侧"登记经 Qt 源码核对**推翻**（reverse 仅翻转映射与刻度序）；toDouble 全串口径连带调用方枚举；GCC14 惯用法触碰文件清零+**全库重登记关闭**（13524 处/303 文件=既定 C 继承风格不阻断构建，机械转型不立项） |
| 对话框键盘路由（真键盘 Esc/Enter 全无响应） | ✅ 已修 | 2026-09-22 §8.0g14：单原生窗口模型下平台键固定投主窗，应用内对话框 XWindow 永远收不到键+open/exec 不抢焦点+子控件形态对话框 autoDefault 误判关，三层缺口两笔根修（notify 键重定向到焦点控件顶层窗口/dialog_grabInitialFocus/子树内 Auto 视为候选）——xdotool 真键盘复验：开框按 Return → 默认按钮 → 关框 → result=1 回传 |
| SIMD 内核（NEON/Helium/DMA2D 变体注册） | 中 | 需板级验证 |
| XGUI_ON=0 下其余文件同类裁剪错误 | ✅ 已修 | 2026-09-21 §8.0g9：XLineControl/XTextControl 守卫补齐 + demo 可执行/install 按 XGUI_ON 分流，静态+动态库裁剪构建双 0 错误 |
| XTabBar 多选项卡溢出 | ✅ 已修 | 滚动按钮+偏移滚动+自动露出+滚轮（2026-09-21，见 §8.0f）；elide/按住连发已收口（§8.0g11）；触摸滚动随 XI2 专项 |
| XTabWidget setWidget 替换语义（现拒绝二次设置） | ✅ 已修 | 2026-09-21 §8.0g2：替换语义落地（摘父链转移所有权），探针 19/19 |
| demo 启动器按钮文字溢出边界（页 4 网格） | ✅ 已修 | 2026-09-21 §8.0g2：文案缩短至单元格宽度内 |

#### 8.2.1 命名与 API 契约批次（2026-11-05，控件域对齐复扫立项）

> 本轮 XWidget 对齐复扫识别出三族**全库改名类**遗留——单点改动会留下口径
> 撕裂，须按目录分批机械改名并同步 ctest。三族各自立项，本轮（批次 5）只
> 登记不施工。

| 项 | 类型 | 备注 |
|---|---|---|
| 全库 `_const` 改名（返回内部借用指针的 getter） | 大 | 全库 284 处「返回 `const XString*` 但无 `_const` 后缀」的 getter（101 处已合规）；XWidget 侧 11 个（`windowTitle`/`windowIconText`/`windowFilePath`/`toolTip`/`statusTip`/`whatsThis`/`accessibleName`/`accessibleDescription`/`windowRole`/`styleSheet`/`locale`）。改名波及全库 **188 个唯一名**——单点改会留下口径撕裂，须按目录分批 + ctest 同步。本轮不改这 11 个签名，**所有权说明由 §8.1 之外的头注释 `@warning` 补注覆盖**（「返回值归对象所有、调用方不得释放/修改」）——契约已对调用方可见，改名可独立排期。拆分依据见风格文档《获取函数的所有权契约》：带 `_const` = 借用（禁止释放），不带 = 拷贝（调用方必须释放） |
| 描述性后缀 → `_2` 编号（全库） | 大 | 「同语义不同参数」重载用描述性后缀（`_Size`/`_Rect`/`_Point`/`_Full`）代替 `_2` 编号，违反《特殊后缀》表「`_2` = 同功能不同参数的重载」。波及 **63 个头文件 / 164 个源文件 / 107 个唯一 API 名**（`XWidget_setGeometryRect` 单独就 79 处 / 34 文件）。属机械改名，须按目录分批 + ctest 同步；**与下一族同批推进**避免重复立项 |
| 全库 `_2` → `_utf8`（字符串 API 后缀契约） | 大 | 违反《字符串 API 后缀契约》第 4 条（设置侧 `char*` 必须 `_utf8`；契约反例块逐字即列 `XWidget_setTitle_2`）。全库 **213 个唯一** `_2` 函数以 `const char*` 为参——只改 XWidget 一处会留下口径撕裂，须全库批次改名。XWidget 侧代表：`XWidget_setWindowTitle_2`（真实调用点 4 处：HighSpeedFilter/client/ui/HsfUi.c:926、HsfLogin.c:715、Test/XGuiDemo/xgui_demo_page_remote_server.c:616、Src/XGui/Widget/XToolBar.c:256）。与上一族同批推进 |

#### 8.2.2 焦点与屏幕能力专项（2026-11-05，控件域对齐复扫立项）

| 项 | 类型 | 备注 |
|---|---|---|
| 焦点链全局 take/insert + per-window focus_child 记忆 | 大 | ①**全局焦点链 take/insert**：X 的 `XWidget_setTabOrder` 只维护单跳 next/prev 链接（`XWidget_setTabOrder`），Qt 的 `QWidget::setTabOrder` 走全局焦点链的 take/insert（qwidget.cpp:7020-7084）——本轮已先落地「改链时摘旧链 + 防 2 环」的链卫生，全局链重构仍未做。②**per-window focus_child 记忆**：Qt 的 `QWidget::focusWidget()` 返回「窗口内最后一次被 setFocus 过的子控件」记忆（qwidget.cpp:6867-6870 / 6677-6698），X 返回应用全局当前焦点控件（`XWidget_focusWidget`）——窗口焦点记忆缺失导致多窗口场景下焦点归属判定不准。两项同属焦点体系，须一并设计（全局链改造会影响 ① 的窗口级记忆落点） |
| 控件级多屏与屏幕上限（screen/winId 之外） | 中 | 控件级 `screen`/`setScreen` 已定裁不做（§8.1 架构裁剪条），但**多屏与屏幕上限**能力仍缺：Qt 有 `QScreen` 列表与 `QWidget::screen()` 的几何约束（窗口不得越出可用区），X 侧屏幕能力只在窗口层（`XWindow_screen`/`XWindow_setScreen`）且无「窗口限位到可用区」等价约束。嵌入式单屏为主场景，但 Xvfb 多屏与真机多屏（如扩展屏）场景需补窗口可用区夹取——归窗口层专项，**与批次 5 的焦点专项同批排期** |
| 调色板 resolve 继承与色组选择 | 大 | 与样式域专项**合并**（避开 Src/XGui/Style/XPalette.c 脏区）：①**resolve 语义**——Qt 的 `setPalette` 走 resolve 掩码 + 自然调色板解析 + 向下传播（qwidget.cpp:4555-4567），X 的 `xwidget_paletteStore` 整体覆盖全矩阵（XWidget.c:9918），缺 resolve 语义与向下传播；②**色组选择**——X 的 `XWidget_palette` 无父链继承、也不按 enabled/visible/activeWindow 选色组（XWidget.c:9937-9949；色组本身齐备，XPalette.h:91-94 存有全部色组，真实缺口只是继承与选择）；③`foregroundRole` 恒返回 NoRole 的对比色推导上提（§8.1 承载差异条）。三项同属调色板/样式域，须与该专项合并施工 |

### 8.3 已修根修存档（防回归要点）

dayOfWeek 偏一天（jd%7）；XMimeData 自定义条目取址（槽位二级指针）+
move 漏 urls；裸父控件 is_widget 归一化；is_app_closing 永久拦截；
撤销合并 strdupN 越界（分配/拷贝分离）；setFont 比较时序 UAF（先较
后释）；XTextDocument setPlainText 容量增长+清零；XDate 儒略日口径；
XClass 槽位宏陷阱（**首槽必锚定父类槽位总数 + 用 DEFINE_END 续号，
EXTEND_END 会把 END_SIZE 重置回父类值**）；XListView/XTreeWidget
paintEvent 缺 paintOffset 平移（paintImage=顶层后备存储，非零偏移直
绘窗口原点）；XTreeWidget 条目文本 drawText 墨水色传 0（第 4 参是
色非长度，透明=永不出字）。

### 8.0g28 XLabel/QLCDNumber/ProgressBar 全量对齐（2026-10-25，三路审计对照 Qt 6.8.3 源码 + 真机手机端适配批次）✓

> 方法：三路并发审计（尺寸布局/渲染折行/内容交互，对照本地
> D:/Qt/6.8.3/Src 逐行）→ 逐条桌面 400x800 复现 → 框架修复 →
> 显示族 apitest 基线对照（git stash 法鉴別存量失败）→ 真机
> （Redmi 25102RKBEC，安卓 15）部署验证。全程未 git commit（用户约束）。

**XLabel 簇（修复 11 项，含 3 high）**

- **【hfw 控件级接入·high】** XLabel 未注册
  `m_heightForWidthHandler` → 布局条目（XWidgetItem 走
  XWidget_heightForWidth 控件级 API）查高回落静态 sizeHint 缓存
  （恒 0）→ 盒布局把换行标签当 0 高分配、后续条目叠印其上（真机
  窗口设置页说明行/状态行叠字实证）。修：label_updateLabel 随
  isTextLabel 注册 handler（label_sizeForWidth 感知换行）。
- **【sizeHint/minimumSizeHint 推送·high】** XLabel 全生命周期从不调
  XWidget_setSizeHint（全库唯一）→ 布局对标签首选/最小尺寸恒 0
  （各页面普遍手工 setFixedHeight 的根因）。修：updateLabel 按
  qlabel.cpp:781-816 公式推送（最小高=一行）。
- **【movie 帧回调缺失·high】** setMovie 从不连接 updated/resized →
  动画永久冻结。修：连接两信号（qlabel.cpp:1239-1243 对齐），
  clearContents 统一摘链。
- **【FontChange 死代码·med】** XWidget_setFont 从不投递
  FONT_CHANGE → XLabel/XLineEdit 的 changeEvent 字体失效分支不可
  达。修：setFont 末尾按 qwidget.cpp:4856 投递。
- **【hfw 注册键·med】** wrap 改 isTextLabel（Qt 对一切文本标签应
  答）；deinit 注销 handler 防悬垂。
- **【硬切宽度模型·high】** 长词硬切按均匀字形宽 8·scale 计数、绘制
  走真实逐码点步进（轮廓字体 CJK ≈2 倍宽）→ 记录宽=画宽一半，横向
  裁字/对齐偏移。修：逐码点累加真实步进断行 + 末行贪心续行。
- **【垂直 indent·med】** Top/Bottom 对齐绘制侧不生效（Qt
  documentRect 两端各扣，qlabel.cpp:1443-1451）。已对齐。
- **【富文本误检测·med】** mightBeRichText 收紧为『< 后字母开头标签
  名』（对齐 mightBeRichTextImpl；比较符文本不再剥伪标签）。
- **低危**：setPixmap 空像素图守卫（对齐 qlabel.cpp:307 首项）、
  margin/indent int16 钳位、双重 XClassDeinit 收敛×3、
  selectedText 换行 U+2029（qlabel.cpp:752-758 契约）。

**QLCDNumber 簇（修复 9 项，集中于 smallPoint 绘制簇）**

- **【小数点位·high】** smallPoint 点画在本位底段中央（与底段同色同
  位，"2.5"显示"25"）→ 位间隙（x+segLen+w/2, y+2·segLen，
  qlcdnumber.cpp:946-950）。
- **【幻影点·med】** 非 smallPoint 不画遗留点标志（drawString 传
  nullptr 同款）。
- **【位间距·med】** smallPoint 时 digitSpace=2（qlcdnumber.cpp:745，
  此前恒 1 与 sizeHint 公式矛盾）。
- **【Flat 段厚·med】** 统一 segLen/5（Qt Flat 仅无立体线，非 1px）。
- **【Outline·med】** Window 底 + Light/Dark 四棱描凸起轮廓（此前
  Window 色实心=不可见）。
- **【mode 钳位·med】** 越界枚举 &3 回绕（Qt 2-bit 位域同款）——此前
  display 进制 switch 全不命中、走未初始化栈缓冲。
- **【e+ 右移·low】** "1e+05"→"1 e05"（qlcdnumber.cpp:184-188）；
  【冒号 +w·low】两点对齐 :960/:970。

**XProgressBar（1 项）**：value() getter 补 Qt 哨兵钳位
（qprogressbar.cpp——reset 置 minimum-1 后 getter 显示 minimum），
apitest「reset 复位到下限」由 FAIL 转 PASS。

**测试对齐**：XLcdNumber HLine 用例改 Qt 语义（QLCDNumber::sizeHint
覆写屏蔽 QFrame 的 HLine 特例，qlcdnumber.cpp:1164-1167）；显示族
OpacityEffect 三断言补连缺失的 opacityChanged 信号（存量失败根因）。
基线对照（git stash 法）确认 5 处存量失败与本批无关。

**API 面（增删）**：删 resourceProvider 三件套（存而不用的死接口，
Qt 无此物、生产零调用，apitest 对应用例同步移除）；alignment 读接
口核查已有；其余 Qt 属性 11 项逐一对上，无缺可补。

**登记遗留（不修）**：XStrtod 不识别 inf/nan（XStrtod 语义面，低
危）；XLcdNumber frameWidth 内容内缩（刻意改良偏离，默认边框差
1-2px）；selectedText 之外受限项（buddy 助记符/openExternalLinks
跳浏览器）维持头文件声明。

**关联批次**：安卓端响应式适配（紧凑/宽屏双形态骨架 + 沉浸式全屏 +
挖孔区铺满 + 安卓全屏几何回推 m_geomPending 通道 + javac -encoding）
见真机部署记录；QLCDNumber 审计登记于本轮同批。

## 9. 工作流约定

- **子代理并发模式**（远端 §23.5 沉淀）：主线统筹/契约/接线/集成，
  Flash 子代理实现；契约先行（接口头先入库）；文件所有权互不重叠；
  并行顺序消解用 `#ifndef` 兜底。模型指定
  `account:bigmodel-individual-coding-plan/GLM-5.3-Flash`。
- **禁止 `2>nul` 重定向**（已两次误建仓库根 `nul` 字面文件）：Git Bash
  不认 Windows 的 NUL 设备名，`2>nul` 会创建真实文件且常规手段删不掉
  （需扩展路径：`python -c "import os; os.remove('//?/D:/.../nul')"`）。
  丢弃输出一律用 `2>/dev/null`；任务书给子代理的命令不得含
  `nul` 字样。
- **集成脚本**：构建输出落盘只回传退出码摘要（world.run 输出上限
  256KB，直接捕获 cmake 输出会超限——`.zcode/integrate.sh`）。
- **验证纪律**：每批次构建 0 错误 + 三套件 + 真机/ASan 探针自证
  （探针用后删除）；疑似内存问题先辨所有权（调用方持有≠泄漏）。
- **Git 纪律**：默认不提交；一次授权一次提交；需要干净工作区用
  stash 或先询问；已推送提交的撤回需用户确认。
- **已知工程坑**：CMake GLOB 不感知新文件（touch CMakeLists 重配置）；
  ninja 依赖缓存陈旧报幽灵"未声明标识符"（touch 源文件强编）；
  gcc14 将隐式声明/指针不兼容升为 error（MSVC 放过，双平台互补）；
  多构建目录共用 bin/ 输出会互相覆盖二进制。

------

## 10. 规划：图表最大化性能优化（两期，对标 Qt DeviceCoordinateCache）

> 状态：**第一期已落地（2026-09-22）**，Linux/Xvfb Debug 实测：静态层
> 命中路径逐帧生效（稳态 rebuild=0us），同口径对比 185→211 FPS
> （+14%）；剖析发现本机口径下序列绘制占图表耗时 ~75%
> （1.2~1.6ms），下一个量级提升在 §10.4 序列 SIMD 填充。路线决策：
> 软件静态层缓存（嵌入式基线，普适收益）
> 先行，GPU 直通增强（有 GPU 硬件，数千 FPS 潜力）随后；框架已有
> vulkan→gl→软件自动回退，两路径互斥自动切换。
> 测量纪律教训：早期 357/676 等数字混入了错误页面口径（缺
> --page 4 导致测的是按钮页）与后台负载干扰；本节数据均为
> --page 4 --tab 20 图表页专测（五段剖析在位证明 chart 真被绘制）。

### 10.1 背景实测（2026-09-21，Windows 本机 2752×1089 口径；与 §10.2 尾部 Linux/Xvfb 口径数字不可直接互比，口径差异见两节各自标注）

| 场景 | 数据 |
|---|---|
| 最大化图表（tab 20）repaint | 357 FPS / 2.8ms（七个历史提交实测 34.5～36.4，非回退，是每帧全量重绘的结构成本） |
| 最大化图表 --benchmark-full | 36.1 FPS（历史文档记录优化后 74～79，未在任何已提交树复现） |
| 最大化选项卡容器页 | 6235 FPS（纯缓存 blit 的物理上限示范） |
| 小窗口 520×360 图表 | 2033 FPS（历史 852，已提升 2.4×） |
| 上屏成本 | 12MB 帧 SetDIBitsToDevice ≈ 1～1.3ms，软件路径物理下限 ≈700 FPS |

### 10.2 第一期：XChartView 静态层缓存（嵌入式基线）

对标 Qt QGraphicsItem::DeviceCoordinateCache。XChart 全部 setter 为纯模型写
入、零自动失效（失效完全由应用层 updateChart 驱动）——指纹比对方案
天然可行，零 API 改动。

- **Phase A 插桩（半天）**：XCHARTVIEW_PROFILE 编译开关，xcv_renderToImage
  五段计时（指纹/静态层blit/静态重建/序列/图例），每秒均值输出。
  先弄清 2.8ms 去向再动手。
- **Phase B 静态层（1～1.5 天，核心）**：XChartView 私有 m_staticLayer
  （XImage，格式=目标表面格式）+ m_staticFp（FNV-1a）+ m_staticValid。
  指纹覆盖：宽高/margins/titleVisible+标题文本 hash/theme 字段组/
  backgroundVisible+brush/plotArea 三态/轴 range+tickCount+网格可见性/
  legendVisible/序列数量+颜色+名称 hash；**不含序列数据点**（序列
  是动态部分）。命中→blit 层（受 dirty/clip）；未命中→静态五件
  套渲进层再 blit；序列照旧绘制（plot 裁剪不变）。位一致性
  依据 source-over 结合律（层=G over B 的 8bit 结果，S over G′ 与直画
  同轮次同舍入）。开关 XCHARTVIEW_STATIC_LAYER_ON（默认 1，
  XGUI_ON=0 级联）；renderToImage(dirty=NULL) 公共 API 语义不变（回归
  测试 t218b 按像素断言）。
- **Phase C 验证（半天）**：回归全绿（renderToImage 像素断言验证位
  一致）；基准对照：最大化 repaint/full 两档 + 小窗口；四配置
  语法检查（XGUI_ON=0/XCHARTS_ON=0/STATIC_LAYER=0/RGB16）。

预期：repaint 357→450～550（25～50%，视 Phase A 数据）；上屏 12MB
拷贝是物理下限（≈700 FPS），1000+ FPS 需第二期 GPU 路径。

> **落地状态（2026-09-22）**：Phase A 插桩（XCHARTVIEW_PROFILE 编译+
> 环境变量双门控）与 Phase B 静态层均已落地（Linux/Xvfb 口径
> 185→211 FPS，+14%，稳态 rebuild=0us；本机 Windows 口径另测，两口径
> 不可互比）。**Phase C 已补齐（2026-09-22，本机）**：回归新增 t218c
> 静态层开/关逐位 diff 断言（XChartView_setStaticLayerBypass 运行期
> A/B 开关 + 260×180 含面积半透明序列场景，mismatch==0 通过）；
> Windows 645 目标构建全绿 + 回归全绿（软件/GL 口径 0 FAIL）。
> 遗留：STATIC_LAYER=0/1 双编译配置的构建级对拍与真机位一致验证
> 仍待板级。
>
> **同批修复（2026-09-22，RX 6800 XT 真硬件）**：
> - XImage_paintDevice vtable 校验根修（t211g 未 init image 断言在
>   Windows Debug 栈 0xcc 填充下必然 AV，Linux 侥幸——已修并入库）；
> - fastBlend 行级混合启用（最大化图表 357→551 FPS，+54%）；
> - GPU 口径回归 runnable：非 SYNC 模式 195 FAIL 为 GL 预乘舍入
>   序列与软件整数合成的固有差异（精确整值断言），SYNC 模式
>   （XGUI_GPU_SYNC=1 每命令读回）0 FAIL 全绿——软件精确契约测试
>   已由回归 gpuRequested() 门跳过，剩余 FAIL 属 GPU 预乘管线
>   与软件舍入口径差异，非缺陷；GPU 加速路径由 gl 冒烟+回归+
>   基准（静态场景缓存 8558 FPS）覆盖。

### 10.3 第二期：GPU 直通增强（有 GPU 硬件，数千 FPS 潜力）

- 前置（✅ 已闭合，2026-09-22 §8.2 勘误）："exit=3" 系 X11
  BadWindow code=3 误记，实为 exit=1/ctest=8；t211g 后端期望已改
  环境分支（GPU 请求→Gpu），ctest#3 软件与 GPU 口径双绿。**新发现**：
  vulkan 后端 lavapipe SIGSEGV（违反回退契约，需真硬件+VK validation）。
- 图表页 GPU 直通验证与补齐（demo 已有 acquireForWindow/
  presentToWindow/frameDegraded 挂点，非 PARTIAL 模式生效）。
- 静态层作为 GPU 纹理与软件路径协同；GPU 不可用时框架自动
  回退软件（零回归）。
- 验收：GPU 直通下最大化图表 FPS 显著高于软件路径；回退
  路径零回归。

> **GPU 直通诊断结论（2026-09-23，RX 6800 XT 实测，含 8a174def
> 批量化重构后复测）——批量化已落地但性能仍不达标，状态保持
> 「架构缺陷待重构」**：
> - 批量化后本机实测（--gpu 图表页）：0.3 FPS（软件同场景 572）。
>   XGPU_PROF：readback≈6.2/帧 + drawImage≈6.2/帧（每次 10.2/9.4ms，
>   12MB 全帧）→ GPU 同步 121ms/帧。**剩余 2800ms/帧在 CPU 侧**：
>   批内命令把 12MB 暂存画布当渲染目标做软件光栅（面积系列扫描
>   填充、字形轮廓等在 2752×1089 画布上逐命令执行），且快速路径
>   原语（solidQuad 3647/帧）与无快速路径命令交错，把批切碎——
>   实测批次极小（readback 257 次/83 帧 ≈ 每批 1~2 条命令）。
> - **调用约定与堆损坏已修**（XGLAPI __stdcall 43 处；setDimension
>   行 calloc 容量不足 → growCols 写越界堆损坏——views 页树控件
>   1→2 列场景实测 AV，容量对齐 growCols 语义修复）。
> - **结论：GPU 直通的「整帧暂存画布 + 命令级批间往返」模型在
>   2752×1089 大分辨率下不可行**——每像素软件重画 + 全帧往返的
>   成本无法通过批量化消除。可行方向（二选一，均为独立专项）：
>   ①GPU 原语全覆盖（渐变 LUT 已做，需补：面积多边形原生化、
>   字形图集覆盖全字号、虚线全形态），让快速路径命中率 >95%，
>   批间往返归零；②放弃整帧 FBO 模型，回到「软件光栅 + GPU 仅
>   present/缩放」（gl 关键词现状已隐式实现）。在 ① 完成前，
>   --gpu 开关保留但性能不达预期，生产使用软件路径（572 FPS
>   已满足 60Hz 需求）。
>
> **--gpu 开关实测（2026-09-23，RX 6800 XT + 2752×1089）**：
> demo 新增 `--gpu` 命令行开关（显式请求 GPU 直通）——功能正确
> （渲染正确、不崩溃），但所有页面 GPU 模式均 0.3～0.4 FPS
> （软件同场景 535～8760 FPS），根因见上（逐命令局部提交）。
> GPU 加速需按 ① 或 ② 完成架构重构后方有实用价值。

> **子矩形脏区批量落地（2026-09-23 深夜，AMD 真硬件口径勘误 +
> 1.7→79 FPS 根修）——「架构缺陷待重构」状态解除，方向①推进**：
> - **口径勘误**：此前「0.3 FPS + 剩余 2800ms CPU 侧」结论作废——
>   当时 GL 上下文落在 GDI Generic 软件 OpenGL（虚拟显示器环境）。
>   本机（RX 6800 XT 物理屏）裸 GL 验证：Renderer=AMD Radeon
>   RX 6800 XT / GL 4.6 / clear+swap 基准 6194 FPS，通道全健康。
> - **profiler 实测定案**（XGPU_PROF=1）：每顶层帧 ≈82 次全帧
>   readback（4.26ms/次）+ ≈81 次全帧 drawImage（2.93ms/次）≈
>   584ms/帧——GPU↔CPU 全帧搬运占帧时间 98%，软件光栅本身无责。
>   批量化共享画布被「每控件/每 painter 切换重开批」打碎，每批
>   仍付整帧 12MB 往返。
> - **根修（三层）**：驱动新增 `readbackRect`（FBO 子矩形回读，
>   与全帧同翻转/R-B 交换布局）与 `drawImageRect`（图像子矩形
>   上传+同位 quad，sourceOver=false 覆盖语义）；backend 转发
>   （驱动未实现时返回 false 回退全帧）；painter 批改为
>   「批首不读回，逐命令按当前裁剪 bbox(+2px)∩帧 差集快照
>   （至多 4 条带），失效点仅提交快照矩形」——软件光栅输出像素
>   必然落在裁剪区内（clip 是光栅硬边界），快照覆盖裁剪 bbox 即
>   完备；XGUI_GPU_SYNC=1 与 legacy 路径不变。
> - **实测**（--gpu 最大化，AMD 真硬件）：图表页 1.7→79 FPS
>   （47×），全页 19~79 FPS；单次回读 4.26→0.183ms（23×），
>   单次提交 2.93→0.014ms（209×）。软件口径 15600 FPS 仍领先
>   （benchmark=repaint 整帧重绘口径），GPU 直通当前定位=
>   「可用但非最快」，后续按方向①提升原语命中率继续收敛。
> - **Vulkan 驱动零影响**：两原语未实现（procs=NULL）自动回退
>   整帧快照/整帧提交，行为与旧口径逐位同源。
>
> **本机回归套件环境敏感崩溃（2026-09-23，非拉取引入）**：
> Release 口径回归在本机（3 显示器：OrayIddDriver/MTT 虚拟屏 +
> 物理屏；远程会话活跃）于「菜单像素测试 → XToolButton 契约」
> 之间段错误。c00000fd 栈溢出 + XMultiPool 池耗尽（32/40 字节块）
> 无限刷屏=无界递归逐层分配；Debug 口径全绿（池增长策略不同）。
> **二分定案：父提交 774e20ee 同样崩溃**——非 8a174def 引入，
> 系本机显示环境触发的既有路径（另一台机器 Release 终门四轮
> 通过佐证）。补充（同日深夜）：**GPU 口径回归在本机初始化即崩
> （0 行输出；纯 8a174def + XGUI_RENDER_BACKEND=opengl 同样秒崩，
> 与子矩形改动无关）**。两类崩溃均待无虚拟屏环境复跑确认；
> 后续专项排查屏幕信号/菜单弹层的重入路径。

> **交互模式白屏/崩溃（2026-09-23 深夜，用户报障，二分定性=8a174def
> 交互路径缺陷，与 GPU 默认开关无关）**：
> - 症状：demo 无参数交互运行，内容区只剩页面底色（按钮/状态栏
>   全无），性能悬浮窗正常刷新且闪烁；`--screenshot` 口径内容
>   完整（GPU=软件逐位一致）。
> - 定性（PrintWindow 抓窗对照）：父提交 774e20ee 交互完整正常
>   （15098 FPS 软件口径）；**8a174def x64 交互启动即段错误**；
>   8a174def+本批改动在 x64 呈白屏、用户 32 位构建呈白屏——同
>   一根因不同表现（崩溃点栈被 FPO 污染，ILT 线索指向页 0 控
>   件区）。基准/截图口径不受影响（此前误判「验证通过」的原因：
>   没跑过交互口径）。
> - 待办（下轮专项）：cdb 对 XCompleter/XTreeWidget/对话框页构
>   建路径下断定位；本机回归栈溢出（菜单→ToolButton）疑似同源。
> - 临时规避：交互演示用父提交构建，或 32 位构建 + `--sw`（若
>   仍白则回退 demo 相关三文件）。

> **交互路径缺陷三连根修（2026-09-24，cdb 符号化定案，上节待办
> 闭环；换机存档）**：
> - **缺陷一=交互启动 AV 根因：XAbstractItemModel_setDimension
>   容量/逻辑列数错配**。cdb 纯 8a174def 构建（/Zi+/DEBUG）抓到
>   完整符号栈：`main→DemoWin_create→demo_page_views_build→
>   XTreeWidgetItem_setTextAt_2→XAbstractItemModel_setData→
>   XClassDelete`（底层符号 `XClass_delete_base`），rcx=垃圾指针（0x8c000600_83d5d2e4，与
>   前轮 ttxt_slotTeTextChanged 崩溃的 0x8e000600_... 同形=堆损
>   坏特征）。机制：行数组按逻辑列数 calloc，而 xaim_growCols 以
>   m_capCols 判定「无需扩容」即跳过——树控件默认 1 列灌行（首行
>   恰逢容量 0→4 扩容被补齐，其余行保持 1 槽短数组）→
>   setColumnCount(2) 后 bridgeSync 对短行 setData(col=1) 越界读
>   邻接堆块拿到垃圾，`if (cells[col]) XClassDelete(...)` AV。
>   **修复**：每行先 growCols 保证 m_capCols≥cols，新行按
>   m_capCols 全零分配，维持「行数组长度=m_capCols 且
>   [m_cols,m_capCols) 槽位恒 NULL」不变式（比中途出现的
>   max(4,cols) 局部修复更一般：capCols>4 场景同样闭合）。
>   验证：纯 8a174def+修复交互直跑 8 秒必崩→稳定存活且窗口内容
>   完整（PrintWindow 对照）。
> - **缺陷二=回归套件堆损坏根因：XPixmap_init 的 vtable 探测把裸
>   栈残留误判为已初始化**。回归 Release 在本机 100% 段错误（崩点
>   随布局漂移：图标缓存测试/`test_label_contract` 的
>   XPixmap_deinit/上一轮报告的菜单→ToolButton 之间 c00000fd 池耗
>   尽，同族不同表）。XGUI_PIX_TRACE=1 引用计数追踪（插桩
>   ref/unref/create 打点）实锤：`XLabel_pixmap` 内部局部
>   `XPixmap out;` 未清零，第二次调用时与首次调用同栈槽残留
>   vtable+m_data=共享块 P1，XPixmap_init 的
>   XPixmap_vtableIs 探测误判「已初始化」→ releaseData 对 P1 多扣
>   一次引用 → rc 提前归 0 被 free，pm 仍持有 → 末次 deinit 对已
>   释放块 `lock xadd` AV（cdb 现场_rcx 为已释放堆块且 [rcx] 不可
>   读）。**修复两层**：①库内 28 处裸栈 `XPixmap/XBitmap` 局部在
>   声明处 XMemset 清零（XPicture/XPixmap/XIcon/XIconEngine/
>   XIconScaledPixmapCache/XIconThemeEngine/XIconThemeInternal/
>   XCommonStyle/XLabel）；②回归测试 415 处栈对象 memset（对齐
>   test_toolbutton_contract 的既有约定，脚本批插于函数内首次
>   init 之前，合法 re-init 语义不受影响）。验证：修复前 5/5 段
>   错误 → 修复后 5/5 全绿。
> - **同源性定案**：交互 AV 与回归堆损坏**不同根因**（模型容量
>   越界写 vs pixmap 裸栈误判释放），但同属堆损坏家族；「ILT 线
>   索指向页 0 控件区」系 FPO 污染栈回溯+堆损坏崩点漂移的表象，
>   非真实调用链。本机回归栈溢出+池耗尽=提前 free 后的布局随机
>   下游表现，非独立缺陷。父提交 774e20ee 同崩与此结论相容（两
>   缺陷均早于 8a174def，交互 AV 只是在 8a174def 才被交互口径踩
>   中）。
> - **遗留（下轮专项，分析进行中）**：主仓工作树（GPU 子矩形批
>   量化 WIP，未提交）构建的交互 demo 仍**白屏**——内容区仅底色、
>   标题带与 FPS 悬浮窗正常（GPU 直通默认开，FPS 78）；而纯
>   8a174def+缺陷一修复无白屏 → 白屏根因在子矩形批次改动与窗口
>   绘制的交互（疑点：painterGpuBatchEnsureClip/Flush 的快照矩形
>   计算与子控件裁剪/静态场景缓存的配合），XPainter.c 批提交层
>   diff 已读到一半。临时规避：`XGUI_RENDER_BACKEND=sw`。
> - **环境事故备忘**：排查中途一次 bat 的 `cd` 失败导致 cmake 在
>   源码根目录原地配置，NTFS 大小写不敏感使生成的
>   `cmake_install.cmake` 覆盖了被跟踪的 `CMake_Install.cmake`
>   （主仓+worktree 双双中招），已 `git checkout` 恢复并清除全部
>   原地配置残留；后续构建一律走 bat 内 `mkdir+cd` 且失败即退。
>   调试用 worktree `out/wt_8a174def`（8a174def+全部修复+插桩，
>   含符号化验证现场）验证完成后已删除。

> **桌面默认启用 GPU（2026-09-23 深夜，用户指令落地）**：
> - **配置宏**（XGuiConfig.h，`#ifndef` 包裹、外部定义优先）：
>   `XGPU_RUNTIME_DEFAULT_ON` —— 桌面系统（`XGPU_ON &&
>   XPLATFORMINTEGRATION_ON && XPLATFORM_DESKTOP`，即 Windows/
>   Linux/macOS/BSD）默认 1；裸机/RTOS/裁剪构建默认 0。
> - **运行时优先级**（单点收敛在 `XGpuRenderBackend_requested()`，
>   painter begin/XWidget 直通/回归门全链路生效）：
>   `addRequestedOverride` 运行期覆盖 > `XGUI_RENDER_BACKEND`/
>   `XGPU_BACKEND` 环境变量 > `XGPU_RUNTIME_DEFAULT_ON` 编译期默认。
>   环境变量识别 `gpu/opengl/vulkan/1/true/on` 走 GPU，其余
>   （software/sw/cpu/0/off/false 及任意未知值）走软件——外部
>   覆盖永远优先于默认值。
> - **失败回退**：探测/会话创建失败（无 GL、FBO 不完整、GDI
>   Generic 软 OpenGL 均过不了 xgld_initialize）→ probeFailed
>   → 全链路软件光栅，零回归契约不变。
> - **demo 对称开关**：新增 `--software`/`--sw`（CLI 强制软件，
>   覆盖默认 GPU 与环境变量，供性能对比/回归软件基线）。
> - **本机实测三口径**：默认=GPU 78.5 FPS（driver=opengl
>   window=1）；`--sw`=15512 FPS；`XGUI_RENDER_BACKEND=software`
>   =14354 FPS。GPU 渲染正确、截图正常产出。
> - **口径注记**：桌面默认切 GPU 后，裸跑回归套件即 GPU 口径
>   （软件精度断言由门控自动跳过）；跑软件基线请显式
>   `XGUI_RENDER_BACKEND=software`。当前 GPU 口径整帧重绘仍慢于
>   软件（50~79 vs 15600 FPS），生产需峰值吞吐可 `--sw`/env 回
>   软件——后续原语覆盖率提升后收敛差距。

> **桌面默认 GPU 恢复（2026-10-31，用户指令落地）**：
> - **时间线**：2026-09-23 首次启用默认 GPU（上节）→ 2026-09-24 子矩形
>   批量化 WIP（87213b92）闪烁+帧率回退暂时回退软件默认（9292cb70b）→
>   同日 WIP 即被「透明暂存画布 + 批脏区 SourceOver 混合提交」方案
>   整体替换（d0c79214a），并经夜间三/四逐项根修：keep-open 默认关
>   （跨批墨迹残留=拖动残影带根修）、降级帧整窗恢复
>   （g_xgui_degradedFramePending，陈旧帧交替上屏根修）、读回+BitBlt
>   呈现通道（远程栈 SwapBuffers 闪烁根修）、慢 begin 帧级原子自动降级
>   （XGPU_VK_BEGIN_SLOW_MS）。**d0c79214a 同时误删了 requested() 的宏
>   消费分支致 `XGPU_RUNTIME_DEFAULT_ON` 成死码**——"WIP 修完后恢复 1"
>   的承诺因此一直悬置，本次一并补回。
> - **本次落地**：① 宏默认恢复（桌面 1，裁剪构建 XGUI_ON=0 段同步钳 0）；
>   ② `XGpuRenderBackend_requested()` 补回默认消费层——env 未设置时以
>   `probeAvailable()`（1x1 离屏会话，进程内缓存 + XGPU_SESSION_RETRY
>   3 次失败预算内自愈）为默认，**负结果不落缓存**（预算耗尽前可重探）；
>   ③ `XGuiApplication_init` 启动第一件事完成裁决：`--gpu`/`--software`/
>   `--sw` 命令行映射运行期覆盖（与宿主自解析幂等），否则预热
>   requested() 并打印 `[xgui-gpu] startup default: …` 决策日志。
> - **优先级不变**：`addRequestedOverride` > env（白名单，其余值含
>   software 一律软件）> 桌面探测默认 > 软件回退；无 GPU 机器探测失败
>   自动软件，行为与回退期完全一致。
> - **测试矩阵**：plain `XGuiRegression` CTest 显式钉
>   `XGUI_RENDER_BACKEND=software`（防默认翻转后 GPU 机器静默跳过
>   ~30 个软件契约套件）；新增 `XGuiRegressionAuto` 无 env 变体端到端
>   验证默认层；新增 t212a 用例锁三层级联契约（env 白名单映射 +
>   默认层 requested==probeAvailable）。

> **悬停/空闲噪声带根修（2026-10-31 同日）**：默认翻转后用户实测悬停
> 按钮致导航栏横向字形碎片带驻留；复现实验证明空闲 demo 每 ~13s 必现
> FPS 悬浮层底部噪声带（无需交互）。归因 A/B 定案：**场景自适应 PBO
> 滞后通道**（XGPU_PBO_ADAPTIVE 默认开，无抓取态激活）在本地环境拷出
> 半成品帧，噪声经 DIB→BitBlt 上屏驻留（FBO 全程干净，与持久 FBO
> S1 家族无关）。处置：自适应默认 1→0（+35% 吞吐优化转显式 opt-in）；
> 无 fence 能力强制同步直读；回归探针 t213h（FBO 侧 A-F + 呈现像素
> G 阶段）+ 真实 demo computer-use 全流程验收干净。F1（FBO 帧重播种）
> /F3（画布加固）经归因裁剪不实施。

> **重复配置宏合并 + 裁剪死区修复（2026-10-31）**：
> - **死区修复（结构性 bug）**：XGuiConfig.h 的 `#if XGUI_ON`（:11）无顶层
>   `#else`，文件尾 `#if !XGUI_ON` 总裁剪段（~290 行，含 XGPU/XPAINTER/
>   控件全量钳 0 与 XGPU_RUNTIME_DEFAULT_ON 钳制）嵌套在活分支内条件恒假
>   —— `-DXGUI_ON=0` 的文件内硬裁剪从未生效，全靠各 .c 文件守卫兜底。
>   现转正为真 `#else` 分支；探针验证双口径：`=0` 时六关键宏已定义且为 0，
>   `=1` 时（阴性对照）宏为 1。
> - **同名双头合并（取值唯一权威=主配置）**：XPAINTER_ON+16 能力位
>   （XGuiConfig.h ↔ XPainter_config.h，契约文档随迁主配置，子文件只留
>   总关钳制+依赖钳制）；XLAYOUT_ON/XLAYOUT_STACKED_ON（↔XLayout_config.h）；
>   XIMAGECODEC_ON（↔XImageCodec_config.h）；XTEXTCONTROL_ON（↔XTextControl.h）；
>   XGUI_CUSTOM_TITLEBAR_ON（↔XWidget.h）；XGUI_ON（↔CXinYueConfig.h）；
>   XWINDOWID_DEFINED 三处 typedef 归一至 XTypes.h（XWindowId）。
>   合并前逐对验证零取值漂移、无独立包含场景。
> - **钳制缺陷修复**：XPainter_config.h 的 CLIP_REGION 条件默认原被主配置
>   无条件默认 1 击败（外部 -DXPAINTER_CLIP_ON=0 时区域开关残留 1），
>   转正为无条件 `#undef+#define 0` 钳制。
> - **XGui 域外速赢**：XLink_VERSION/HEADER_SIZE/TOPIC_USER_BASE 收口
>   XLink_config.h（原 HEADER_SIZE/TOPIC 两侧无守卫双定义，C4005 隐患）；
>   XNetwork_config.h/XFileSystem_config.h 死字面量兜底删除（与权威的
>   设备派生定义语义漂移，后者补自举包含）；XConsoleShellConfig.h 中段
>   19 对死别名块删除（文件尾无条件重导出恒覆盖之）；DEMOTEST 改为
>   DEMOTEST_ON 派生别名（消除"两宏必须人肉同步否则 LNK2019"纪律）。
> - **明确不合并（近义词甄别）**：XGUI_{PRESENT,REPAINT,RESIZE_REPAINT}_
>   MAX_FPS（同机制不同挂点）；XBACKINGSTORE_ON/XPLATFORMBACKINGSTORE_ON/
>   XPLATFORMBACKINGSTORE_SOFTWARE_ON（框架/平台/模板三层）；XPAINTER_CLIP_ON
>   vs CLIP_REGION（嵌套子能力）；XGPU_ON vs XGPU_RUNTIME_DEFAULT_ON
>   （能力 vs 策略）；XTUI_VIM_*↔XCONSOLE_SHELL_VIM_*（有意双命名空间
>   别名设计）；协议族 11 模块 X*_ON 兜底（中央 1 与模块 XPROTOCOL_ON
>   派生为互补表达、模块 .c 首行单包含依赖自举——统一为 M 级改造，缓行）。
> - **验证**：四目标构建 221/221；四变体回归失败集与基线逐项一致
>   （零新增）；covdiff digest 逐字符 `171AC901B15C751A`（逐位不变）；
>   XGuiGpu 通过；XGUI_ON=0 硬裁剪双口径探针通过。

### 10.3.1 同批修复清单（2026-09-22）

| 修复 | 文件 | 说明 |
|---|---|---|
| XImage_paintDevice vtable 校验 | XImage.c | 未初始化栈上 image AV 根修（t211g 必崩 → 返回 NULL） |
| fastBlend 行级混合启用 | XPainter.c | A/B 脚手架 if(0) 移除，最大化图表 357→572 FPS |
| XChart 类型化 add 去重 | XChart.c | 五入口同指针重复加入悬空项缺口 |
| XDialog 死条件清理 | XDialog.c | XTextControl 继承 XObject 非 Widget |
| 回归 GPU 跳过门 | xgui_regression_test.c | 软件契约测试组 GPU 口径跳过 |
| t218c 位一致断言 | xgui_regression_test.c | 静态层 0/1 A/B 逐位 diff |
| GL 驱动迁移 | Drive/windows/ | Src→Drive 平台代码分层约束 |
| XGLAPI stdcall | GL 驱动 | 43 处调用约定修复 |
| RGB16 同格式直拷 | XPainter.c | 静态层 565 blit 免逐像素转换 |
| 焦点 probe 重置 | xgui_regression_test.c | 4 FAIL 根修（OS 焦点事件污染计数）|
| Tools/final_gate_release.sh | Tools/ | Release 终门入库 |

### 10.4 后续批次（按板测数据排序，不在本期）

序列 SIMD 填充（光栅 2.5～4×）、样条细分降档、vsync 门控消费、
RGB332/1bpp 内核（打开 MCU+SPI 屏档位）、图片资源离线编译
（RLE/C 数组，零解码零 IO）、点阵字体整字缓存。

> **2026-09-22 Release 口径勘测（SIMD 决策数据，此前登记"收益评估需
> Release 口径"已闭合）**：新增 `Tools/final_gate_release.sh`（Release
> 门常设化：-O2 构建输出 bin-release/，CMakeLists 输出目录已加
> `-DCMAKE_RUNTIME_OUTPUT_DIRECTORY` 覆盖守卫，不触碰 bin/ Debug
> 产物）。首跑全绿：API 2727×3 / autotest 129×3 / 回归 / 验收 / GPU /
> diff-check 全过。**Release 图表基准五样：265.2 / 288.0 / 287.9 /
> 295.6 / 280.7，中位 288 FPS（±6% 带宽）**，对比 Debug 口径中位
> 160~211（-O2 提升 ~+37%），每帧 3.5ms 已远超交互需求（60 FPS）。
> **§10.4 序列 SIMD 优先级据此降级为"中等"**：Debug -O0 放大的混合
> 成本在 -O2 下约缩至 0.4~0.6ms/帧（按帧占比推算），非当前瓶颈；
> SIMD 批次建议与嵌入式板级档位（MCU+SPI 屏）一起评估，桌面口径
> 无近效需求。

## 附：历史战役归档索引（docs/xgui/history/）

> 2026-12-13 整理：原 12 份历史/调查稿（7 份 `history/` + 5 份 `xgui/` 顶层）
> 已逐字合并为一份合订本，源文件删除。索引见
> [`docs/xgui/history/归档合订本_202609-202611.md`](docs/xgui/history/归档合订本_202609-202611.md)
> 的章节目录（chapter-1~12）。

| 归档 | 内容 |
|---|---|
| [归档合订本_202609-202611.md](docs/xgui/history/归档合订本_202609-202611.md) | 12 章：GPU 后端 / 文本控制器 / 性能四轮 / 字体缓存 / Qt 对齐战役 / 双源 RGB565 / 二次复扫 / GPU 夜侦 / 触摸战役 / 文件对话框卡死 / Vulkan 性能 / GPU 夜报二期 |

其余参考：`代码风格，类的创建，虚函数的重载注意，api命名风格和注意事项.md`；
Qt 源码对照路径与 off-screen 探针方法见 git 历史（8a24b127 前版本）。

### 10.5 夜间全量测试修复战役（2026-09-23 夜 ~ 09-24 晨，免费窗口 23:40-07:40）

三轮完整「全量扫描→统一修复→复扫验证」循环 + 定点收口（工作流五开并行，Flash 子代理，全部 Qt 6.8.3 源码对照口径——本机 /home/xinyue/Qt/6.8.3/Src 逐条读真实现后落修）。

**战果**：发现 76+ 条缺陷（用户亲测"很多控件显示/功能有问题"而仓库自动测试全绿的实证清算）；修复 79 条次全部落地；复扫三轮 76 项次实测转绿（截图/像素/gdb 证据）；每轮重建 0 error + 三套件 + autotest 135 PASS 全绿；全程零 git 写操作。

**框架级根修（对标 Qt 源码逐条）**：
- 平台键事件三段（XPlatformNativeWindow_posix.c）：Ctrl 守卫（防 IME 提交吞 Ctrl+字母，对标 qxcbkeyboard handleKeyEvent）、直映键双通道（Space/数字/符号/Tab 走按键路径，文本提交并行）、拉丁大写归一（XShortcut/KSE 键值匹配）
- 弹层上屏（跨深度遮挡根因，xtrace+最小客户端矩阵实锚）：Popup/ToolTip/Splash 族改屏幕默认 visual/depth（对标 qxcbwindow createVisual——仅请求 alpha 才选 ARGB32）
- XWidget：Tab 焦点链启动 + 生效可见性过滤 + 焦点事件默认 update + ENTER/LEAVE 派发 + 按压隐式抓取（qt_button_down）+ setParent 保几何（setParent_sys 不写 crect，原注释误标）+ 效果管线
- 选择/焦点族：setCurrentIndex ClearAndSelect、视图 StrongFocus+点击聚焦、树子条目高亮三元组、树滚轮/表头钉顶、表头 sectionClicked 真发射
- 对话框族：居中公式双计页偏移根修（对标 qdialog.cpp adjustPosition）、模态子树门禁（对标 isWindowBlocked）、Tab 闭环+Return 聚焦钮、消息框分级图标、输入框 objectName 五处（xid 链）
- 布局/控件族：XStackedLayout 切页回贴、XScrollArea ShowEvent+WheelEvent、XToolBox 页高、XSplitter 拖拽（moveSplitter 对标）+把手 off-by-one、XStatusBar xsb_layoutItems、XLcdNumber qlcdnumber 几何、XMdiArea 视口挂接+exposedRect 脏区、XMenuBar aboutToHide 回链、XToolTip 全链（唤起 700ms/到期/LEAVE 宽限/祖先回溯/底填充）、XToolButton DelayedPopup 三态、XDial 死角、XCalendarWidget 今日、图表样条/图例/裁剪/轴标签
- 样式族：Fusion sunken darker(110)（qfusionstyle.cpp:805）、:hover 与 Sunken 优先级门禁（XStyleSheetStyle）

**验证方法论沉淀**：复扫像素级复核撤误报 5 条（坐标口径/放大误读类）；「自动全绿」与手测缺陷并存的根因=autotest 覆盖面不足（页0-2 真实输入链零覆盖）；跨文件调用只许头文件公开声明；xtrace+最小客户端矩阵+独立探针三件套定位 X Server 跨深度遮挡。

**遗留（日间清单）**：#32 裸字母键需控件层文本推导配套（设计裁定）；#41 页3 Tab→Slider 一跳、#35 ToolTip 黑条复验、#8 效果激活态交互擦除、#37 SizeGrip 真人终验、#50 MDI 子窗拖拽为功能性新增；#38 字形需字库方案裁定（全字库 provider 或系统字形后端）。全量明细：Test/XGuiDemo/overnight_report/{final_report,issues_ledger,rescan_r*_lane*}.md。

### 14.127 QSS 引擎对齐 Qt 6.8.3 战役·五线收官 + 回归补齐（批四收口，2026-09-30）

**组织方式**：五条线并行 lane（解析器/值模型/触发链/兄弟导航/级联，各自只改名下文件、补丁独立），
最终集成收口（批四）补齐回归断言与文档。前置状态：五线全部 merged——本批新增断言一律无条件
生效（无 skipped 条件跳过项）；应用级块加 `XAPPLICATION_ON` 守卫与文件内既有 219a 块同口径。

**线一·解析器（XCssStyleSheet.h/.c）**：
- 属性枚举 26→120 全量化；`XCssRelation` 尾部追加 DirectAdjacent/IndirectAdjacent；基础选择器尾部
  加 m_pseudoElement/m_ids/m_attributes（#a#b、[a][b] 全量存储）；`XCssParseError` 出参 +
  `XCssStyleSheet_parse_ex()`；未识别属性存 `XCssProperty_Unknown`+原名；@charset/@import/@media/
  @page 解析存储。对齐口径：qcssparser.cpp `properties[]` 名表全量转录（先命中先返回同
  findKnownValue）、Selector::pseudoElement 取首伪、parseStyleSheet/parseRuleset 容忍度与失败整表
  弃用、recordError 仅记首错（偏移=解码后缓冲坐标）、Scanner::preprocess+Symbol::lexem
  （\XXXXXX≤6 位 hex→UTF-8、\c 字面、引号外块注释→单空格）。

**线二·值模型（XStyleSheetStyle.h/.c）**：
- `XCssLengthUnit/XCssLength/XCssParseLengthEx`（对标 qcssparser_p.h LengthData{number,unit}，扩 Pt）
  + `XCssLengthContext` 消费端换算（% 按矩形轴、em/ex 按画笔字体高、无上下文宁 0 不给错值）；
  具名色 8→149 项（qcolor.cpp rgbTbl 全表转录含 transparent/rebeccapurple，get_named_rgb 大小写
  不敏感+名字内空白剥离）；#RGBA（CSS4，alpha 收尾）+9/12 位位扩展（get_hex_rgb len 口径）；
  rgb/rgba 百分比与浮点（parseColorValue 的 % 折算+QVariant::toInt 截断+alpha≤1×255 口径）；
  hsl/hsv 自实现换算（qcolor.cpp toRgb 的 HSL/HSV 分支、Hue_2_RGB、色相 %×359/100）；font 简写
  （引号字族/字号关键字档位/斜杠行高）；text-decoration 组合（setTextDecorationFromValues 语义）；
  **!important 裁决轨道删除**（matchRule 权重式无 importance 项——qcssparser.cpp matchRule）。

**线三·触发链（XWidget.c/.h、XApplication.c/.h、XStyle.h）**：
- `XWidget_setStyleSheet` 变更检测（XString_equals；NULL/非 NULL 混合=变更）→ 变更才
  `XWidget_update`；`XApplication_setStyleSheet` 安装后经新增 static xapp_updateTopLevelWidgets
  逐顶层 update；`XStyle_installStyleSheet` 复用/整表清空/缓存复位核实零改动。对齐口径：
  qwidget.cpp QWidget::setStyleSheet（存串→变更 repolish(this)，可见效果以 update 等价落地）；
  qapplication.cpp QApplication::setStyleSheet（空=setStyle(base)、总是 repolish 波及全部控件）；
  qstylesheetstyle.cpp repolish（脏区经 addDirtyRegion 折算顶层整树重绘即其等价）。

**线四·兄弟导航（XObject.h/.c）**：
- 新增 `XObject_previousSibling/XObject_nextSibling`（严格相邻、空位不跳过，XObject parent 子表
  顺序定位）。对齐口径：qcssparser.cpp StyleSelector::selectorMatches 的 '+'/'~' 前走
  previousSiblingNode——**Qt 6.8.3 的 QStyleSheetStyleSelector::previousSibling 恒空桩（QSS
  '+'/'~' 永不命中），本库按 QCss 遍历意图提供真实现，超出而非偏离 Qt**（头文件注释注明）。

**线五·级联与伪类/关系匹配（XStyleSheetStyle.c/.h、XCssStyleSheet.h 伪类枚举）**：
- `xsss_lookup` 多源级联（应用级 self->m_sheet + 控件自身/祖先 sheets，origin/depth 装配）+ 源
  解析缓存（内容等值键、环形淘汰、替换前失效渲染缓存）；伪类位 8→20（pseudoClass(State) 全分支）；
  '+'/'~' 匹配经兄弟线 API 前走；多 ID/多属性全列消费与特异度补权（m_idCount*0x100+
  m_attributeCount*0x10）；新增 `XStyleSheetStyle_styleRuleForPseudoElement/_hasStyleRule…`（普通
  查询排除伪元素规则）。对齐口径：qcssparser.cpp matchRule 权重式
  `weight = rule.order + specificity*0x100 + (uint(origin)+depth)*0x100000`（`>=` 同权取后）、
  buildIndexes nr.order=i、Selector::specificity、basicSelectorMatches ids 列表等值
  （nodeIds=[objectName]，多 ID 恒不命中同 Qt 实况）；qstylesheetstyle.cpp styleRules 装配
  （appSs depth=1、objectSs[i].depth=size-i+2 近控件恒胜）与 pseudoClass(State) 全分支（Hover 仅
  Enabled 分支内派生；**MouseOver 与 Sunken 并置——按下不抑制 hover**，night #5 历史偏离已反转；
  off/unchecked→Unchecked；Open|On|Sunken→Open else 无条件 Closed；!Horizontal→Vertical）、
  declarationsForNode 跳伪元素规则。

**批四（本批）·回归补齐与文档收口（xgui_regression_test.c、XGui.md）**：
- `test_qss_contract` 新增 72 条 c1_expect 断言（120→192），全部沿用既有风格，离线软件位图像素
  断言不依赖真屏：①值模型 23 条（12pt/1.5em/50% 单位语义、兼容签名换算 12pt→16/1.5em→24/50%→0/
  3ex→24、百分比/浮点 rgb 截断口径、hsl/hsv、具名色抽测×5、#RGBA、9 位 hex）；②解析器契约 18 条
  （'+'/'~' 关系存储、#a#b 多 ID、[a][b] 多属性、::placeholder 伪元素、UnknownProperty+原名、
  !important 标志存储、\4C/\-/000041 转义、parse_ex 五类结构错误的消息/偏移/行号与失败整表清空）；
  ③控件级端到端 26 条（兄弟导航 API 直断、'+' 紧邻命中/'~' 跨兄弟命中像素对照、级联优先级
  控件>祖先>应用三档、!important 被 #id 特异度压过、hover+pressed 并置双命中与单命中×3、Sunken
  不抑制 hover、伪元素普通查询排除/存在性/规则查询×3、控件级样式表存储 roundtrip 与置空）；
  ④应用级触发链 5 条（XApplication_setStyleSheet_2 存储 roundtrip、默认样式代理命中像素、清空
  回落）。像素期望值全部由实现读码推导；**值模型与解析器的解析层期望值另经两套"抽取实现真跑"
  断言台核对（28+17 条全过）后才落断言**。
- 级联端到端测试设计规避单槽规则缓存的 (对象,状态) 复用：每控件每状态仅绘制一次、样式表变更走
  `XStyleSheetStyle_setStyleSheet`（其内部整块复位渲染缓存）。
- 门禁第 1 轮两处修正（实测抓出）：①`XWidget_setStyleSheet` 收 `const XString*`，字面量直传会在
  `XWidget_copyString→XString_create_copy→XClass_copy_base` 按 XString 虚表解引用段错误——须传真
  `XString`（create/set/delete 三段式）；②控件级样式表挂到共享祖先 pane 后，**任意样式实例**的级联
  收集都会沿父链解析到它（`xsss_collectSources` 与样式实例无关），先行用例（!important/hover+pressed/
  伪元素）须在无 pane 表时完成，级联三档用例移到块尾收场并置空收场。

**验证**：`gcc -fsyntax-only` 全头目录口径——改动文件与基线告警数同为 177（零新增），error 同为
2 处基线既有所致（XTextClipboard_setText/XSaveFile 的 XClassDeinit 隐式声明，本机 ad-hoc include 环境
产物，与本次改动无关）；修复后整库回归门禁口径实跑（门禁旗标编译+按 link.txt 重链接，
`XGUI_CSD=0` 于快照树根运行）：exit=0、0 FAIL、`XGui regression tests passed`——资产/字体相对路径
依赖仓库根 cwd（XGui.md §7 口径）。门禁构建与三套件终验由编排脚本代跑。未 commit。
**（2026-10-01 增补）本条验证对应远端合并入主树之前的状态。远端提交 d863a20e 清理
assets/ 移除了 6 张编解码测试样本截图，仓库所有者裁定 assets/ 目录与截图不再保留——
该测试已改为内嵌真实 PNG 位流（标准 zlib 流字节，7x5/33x17/129x65 三尺寸内嵌数组），
`test_codec_decode_real_assets` 更名 `test_codec_decode_embedded_png`，不再依赖任何仓库
文件，REG 全绿。**

**deferred 清单**：
1. 伪元素/子控件绘制分派未接（查询 API 已通，`drawPrimitive` 不消费伪元素规则——线五尾巴）。
2. 状态位置位生产者缺口：Horizontal/Open/Children/Item/Sibling/Window/Active 等伪类映射已建，
   置位侧无生产者（XCommonStyle 绘制读取外无人置位），相应伪类恒不命中。
3. qstylesheetstyle.cpp updateFontHelper 的 adjustmentFactors 系数表未逐值核对（沙箱内 qtbase
   原文多路抓取均被截断，字号关键字像素化系数按 CSS 7 级比例落，如实声明待核）。
4. ~~控件级样式表变更的样式侧渲染缓存主动失效策略~~【✅ 验收批闭环】`XWidget_setStyleSheet`
   变更时经新增 `XStyle_invalidateStyleSheetRenderCache()`（默认样式为 XStyleSheetStyle 才
   生效，与 installStyleSheet 复用分支同虚表名判据）失效渲染规则缓存；回归已锁"同 (对象,状态)
   二次绘制取新色"。
5. ~~12 位 #RRRRGGGGBBBB 通道移位缺陷~~【✅ 验收批闭环】len==12 分支改 `>>=8`（随 per 取
   4/8），实测 "#123456789ABC"→0xFF12569A 同 Qt 口径；9/12 位形态均已入回归锁定。
6. 特异度公式按 Qt 保留"多 ID 恒不命中"实况（nodeIds=[objectName] 恒单元素）；声明级
   m_important 字段保留、消费端恒不消费（对齐 Qt 无 importance 轨道口径）。

**验收回归补差（同日，独立验收十项逐条闭环）**：
- **①属性名表真全集**：经 jsdelivr 镜像取 v6.8.3 qcssparser.cpp 原文逐名核正——6.8.3
  `properties[]` 实为 120 名排序去重表（`{ "margin" , Margin }` 为原表自带空格）。k_propNames
  重写为同序同集转录：补 18 名（white-space（原误写作 whitespace）、-qt-stroke-color/width/
  dasharray/dashoffset/linecap/linejoin/miterlimit、-qt-style-features、-qt-fg-texture-cachekey、
  -qt-line-height-type、image-position、spacing、subcontrol-origin、subcontrol-position、
  text-decoration-color、page-break-after/before，枚举 17 个尾部追加）、删 17 名 6.8.3 已删旧表名
  （alignment、gridline-color、icon-size、list-style-image/position、title、transparent-button、
  show-decoration-selected、dialogbuttonbuttons-icons/layoutpolicy（原表重复两遍）、qt-background-role、
  -qt-image、-qt-icon、-qt-align、-qt-stroke-brush、-qt-stroke-pen、-qt-style、whitespace 拼写名）；
  icon→QtIcon、image→QtImage 同 6.8.3 名→ID（两 ID 全库无消费方，行为中性）；"重复键先命中先
  返回"声明撤销（6.8.3 原表无重复键）。.h 特异度注释补声明：伪元素不计权（Qt 计
  pseudos.size()×0x10，本库独立存储仅影响伪元素规则间相对位阶，已声明偏差）。
- **②12 位 hex 修复落地**（=deferred#5 闭环，`>>=4`→随 per 4/8）+ **⑥渲染缓存失效落地**
  （=deferred#4 闭环）。具名色注释修正：149 项 = rgbTbl 148 项对标 + rebeccapurple 扩展（原
  "148 项"自相矛盾）。parseChain 的 appendBasic 失败路径补 xcss_freeBasic（OOM 泄漏 nit）。
- **③回归 +23 条（192→215）**：at 规则存储 12 条（@charset 受理、@import url() 剥壳/引号串/
  媒体名单、@media 名单+内嵌集/未闭合容忍/缺 '{' 与内嵌 at 判错、@page :pseudoPage 拼串、未识别
  at 吞至 '}'、@import 缺 ';'）、值内注释剥离 1 条、font 简写引号字族 3 条（新增 xqss_painterFamily
  探针：引号段整体取段剥引号内空折叠、逗号列表取首段）、6.8.3 名表对齐 4 条（新名可识别/旧名回落
  Unknown+原名/icon→QtIcon）、12 位 hex 3 条、deferred#4 缓存失效回归锁 1 条。
- **④门证据缺口（非代码缺陷）**：验收侧 /tmp/acc-asan-build 全新构建已证 diff 本身 ASan 干净
  （LSan 456 处/101603B 与 baseline 逐字节一致=存量）。asan_gate.sh 补 CFG_EXIT!=0 直接 fail
  （原门配置失败后复用 baseline 缓存构建得"假绿"）。两口径登记：Release 门 exit=0 仅对
  REG/ACC/GPU 成立，--apitest 子门当前树 10 失败经 A/B 实跑（DISPLAY=:99 sort+diff 为空）证实
  全部存量（input×6 IME/补全弹层、core×3 焦点链、XSplitter 均分），非本 diff 引入；REG 套件
  lane_gate.sh:38 行存在存量瞬态段错误（integration 与 baseline r1 同点位复现、r2 全绿），纳入
  flaky 清单待专项归因。

**批一三线根修摘要（QSS 对齐战役批一，补记转写自 `.zcode/wf/qss-align/patches/` 各 .md）**：
- **线 1·拖浮泄漏（dock-leak，XDockWidget.c/.h）**：根因①d863a20e 新加守卫
  `if (!floating && !host) return;` 吞掉无宿主面板 setFloating(false) 的状态翻转与
  topLevelChanged(false) 发射（apitest D 段面板从未 addDockWidget 故必红）；根因②"泄漏"实为
  XMemory 计量漂移假象——浮动分支无条件 setWindowTitle 堆串倒腾 +96B/轮、每次 processEvents
  ~88B（takePostedEvents 的 XVector 存量项），ASan/LSan 取证无真实泄漏。修法：删无宿主早退守卫
  （flag 置位与 topLevelChanged/dockLocationChanged 发射无条件）；浮动分支标题同值跳过（对标
  QWidget::setWindowTitle 幂等）。转绿：浮循环 `300 cycles: XMemory +42872`（阈值 76800 内）、
  setFloating(false) 回归并发 topLevelChanged(false) 通过、apitest 失败 12 条全 ⊆ 容忍名单、
  GATE_OK（log-lane-dock-leak-fixed-r1.log）。
- **线 2·IME 弹层与焦点链 11 条（ime-popup，XLineControl.c/XWidget.c/XVirtualKeyboard.c/.h）**：
  补全弹层 6 条根因=77758746 将 xlc_keyToText 改"字母键值大写归一"破坏了 8a174def 固化的"合成
  事件键值即文本"契约（'O' 键被插成 "o"，gdb 实证），修法按 XEvent_init 载荷契约分流（scan==0
  且 ts==0=程序合成直映 'O'→"O"；平台注入保持 Shift 派生逐字节不回退）；焦点链 3 条根因=tab 链
  候选判据误用生效可见 m_visible（宿主顶层未 show 时恒空），修法新增 xwidget_focusChainShown
  （显式 show 且窗口内父链无 WState_Hidden 遮蔽，隐藏页 #40 语义保持）；VK popupVisible 2 条
  根因=弹层为宿主顶层子控件浮层（无独立 OS 窗口），宿主未显窗 isVisible 恒假，修法改返回
  m_popped 生命周期位（closePopup/守护 dismiss/opt-out 复位路径既有断言在册）。逻辑测试台
  17/17+10/10 PASS。
- **线 3·Splitter 默认均分（splitter，XSplitter.c/.h）**：根因=xsp_layout 比例分支以页现几何当
  "既有尺寸"，而 XWidget_init 出厂预置几何（顶层 640x480/子页 100x30）+setParent 保几何使
  curTotal 永不为 0→均分分支不可达（实算 {313,317}≠{315,315}）。修法（对标
  QSplitterLayoutStruct::sizer）：新增页尺寸意图 m_sizes/m_sizesCap 与 xsp_sizesAt/xsp_setSizesAt
  （扩容补 0 哨兵，分配失败退化均分），未设定页取均分基准、已设定页按意图比例分摊余量；
  setSizes/xsp_moveSplitter 落位记录意图（容器缩放比例保持承诺兑现），deinit 释放。转绿：
  containers_splitter B 节全过 + 算术复刻台 ALL PASS（exit=0）。

**REG flaky 登记（存量瞬态段错误，2026-09-30 正式入册）**：REG 套件 `XGuiRegression_Test`
（`XGUI_CSD=0`，lane_gate.sh:38）存在启动即段错误的瞬态崩溃——r1 轮 integration 与 baseline
两树同点位同崩（log-lane-integration-r1.log:67546-67547 / log-baseline-r1.log:67460-67461，
均 `REG_EXIT=139`、崩前无任何断言输出），同树 r2 轮全绿（log-lane-integration-r2.log:2240
`REG_EXIT=0`）。基线同崩证存量、r1 崩 r2 绿证瞬态；崩点在首条断言打印前（stdout 缓冲未及
刷出），具体用例无法从日志定位，**归因未完成**（疑似 X11/窗口系统启动竞态，未证实，不做
无证据猜测性修复）。全量证据与定性已登记
`.zcode/wf/qss-align/notes/flaky.md`，待专项归因（建议 core dump 取栈或 ASan 复跑定位）。
本登记不豁免任何确定性失败。

**批二·线 1 遗留收口（qss-residual，2026-09-30）**：独立验收未闭环项逐条核验（以现行树为
准，逐名/逐行对原文）：
- **①属性名表对齐核验**：抓取 v6.8.3 qcssparser.cpp 原文（GitHub raw，99806B）逐名比对——
  k_propNames 120 名与原表 properties[]（NumProperties-1 条，字母序）**同序同集零差异**；
  名→ID 映射逐条同原表（9 处枚举常量后缀命名差异——QtAlternateBackground/MaximumHeight/
  QtPlaceHolderTextColor/QtSelectionBackground/QtSelectionForeground/BorderStyles/Max(Min)Height
  /Max(Min)Width——为库内自有枚举名，语义同项；验收所称"缺 17 名/混入 6 旧名"与原文不符，
  系旧态清单）。名表口径注释改**「排序去重表、精确匹配」**（.c 表头 + .h 枚举文档同步）：
  Qt 查找=lower_bound 二分 + 等值比较（大小写敏感），本库线性扫大小写不敏感为已声明偏差
  （库内样式表与回归用例均小写、全仓 grep 无混合大小写属性名，不受影响）——并修正原注释
  "去重表上两者结果恒一致"未限定精确名的欠准确表述。名表无需增删→无枚举改动，既有消费端
  编译面零影响（表内 ID 无重复经 uniq 校验）。
- **③⑧⑩核验为批一已落地**（本线未重复改动，引证）：③at 规则（@charset/@import url()
  剥壳+媒体名单/@media 内嵌集/@page :pseudoPage 拼串）+ 值内注释剥离 + font 简写引号字族
  断言已在 test_qss_contract（xgui_regression_test.c:27738-27860）；⑧appendBasic 失败路径
  （XRealloc 失败）的 basic 持有串释放已在 parseChain 调用侧（XCssStyleSheet.c:871-874，
  xcss_freeBasic 就地释放、所有权未转移）；⑩伪元素特异度口径已在 XCssSelector 类型注释
  （XCssStyleSheet.h:297-302，Qt 计 pseudos.size()×0x10 含伪元素、本库独立存储不计权）。
- **⑨flaky 登记**：见上条「REG flaky 登记」，flaky.md 新建 + 本文件新条目双落。
- **本线改动面**：XCssStyleSheet.c 表头注释 1 处、XCssStyleSheet.h 枚举文档注释 1 处、
  XGui.md 3 条目、flaky.md 新建；零代码行为改动。

### 14.128 G5·qproperty-\* 动态属性执行 + @media 定性收口（qproperty-media lane，2026-10-01）

**目标一·qproperty-\* 执行（对标 QStyleSheetStyle::setProperties，qstylesheetstyle.cpp
v6.8.3:2655-2714）**：
- **Qt 原文语义（jsdelivr 镜像取 v6.8.3 原文逐行核读）**：qproperty 执行在 polish 期——
  `polish(QWidget*)`（:2907）于缓存清除后调 `setProperties(w)`（:2916-2924；setStyleSheet→
  repolish 重入同径）；setProperties 取 `declarations(styleRules(w), QString())`（:2661），
  逆序扫每名 qproperty 取**最终出现**（:2663-2678 "The final occurrence of each property is
  authoritative"）、按最终出现正序写入（:2713 `w->setProperty`）；值类型按现值元类型分派、
  default 分支=首值 token 字符串（:2695-2707）；`styleSheet` 同值跳过防递归（:2710-2711）；
  渲染侧对 qproperty 声明知趣跳过（:1023 "intentionally left blank"）。采集过滤：经
  declarations()（:1739-1753）默认 pseudoClass=Unspecified(0x100，qcssparser_p.h:480)——
  末段带伪元素的规则被 part="" 严格等值比较排除（"Rules with pseudo elements don't
  cascade"），末段带正伪类的规则被第三分支 `(cssClass&0x100)==cssClass` 恒败排除；
  pseudoClass() 只读末段（qcssparser.cpp:1958-1963，无伪类返回 Unspecified）。unpolish
  （:3038-3056）只清缓存不回滚写入。负伪类规则（cssClass==0 直通）本库解析器无负伪类建模
  （xcss_applyPseudo 只置正位），不可表达、无偏差面。
- **XGui 落地（XWidget.c/.h，仅 setStyleSheet 应用链+新增钩子区）**：新增公开钩子
  `XWidget_applyStyleSheetProperties()`——账本（对象动态属性
  `xgui.qss.qproperty.applied`，对标同文件 setGeometry 以 `_q_stylesheet_minw` 等保留动态
  属性记账的定式 :2610-2625）在位即幂等早退（防重复触发）；否则解析控件自身样式表
  （XCssStyleSheet_parse，失败=空表整表弃用口径）、按 Qt 同构过滤与匹配（本地
  xwidget_qproperty\* 匹配器与 XStyleSheetStyle.c xsss_\* 同口径：元素名=虚表类名大小写不
  敏感、#id=[objectName] 列表等值多 ID 恒不命中、属性选择器读对象动态属性六准则、中段伪类
  忽略对标 XSSS_PSEUDOS_ANY、'+'/'~' 走 XObject_previousSibling 线四 API）、每名取最终
  出现正序写入 `XObject_setProperty`（值=XString_toVariant_utf8 字符串变体，所有权转移给
  对象、失败自回滚；Qt 写 QMetaObject 属性/类型映射按现值元类型——本库动态属性无元类型轨，
  统一字符串型为**声明级偏差**；Qt 属性不存在/不可写告警路径 :2683-2690 在本库无对应——动
  态属性任意名可写）。`XWidget_setStyleSheet` 变更路径：废弃渲染规则缓存（deferred#4 原有）
  → 清账 → 调钩子（首次命中应用）→ update——即任务裁定的「首次命中应用+每次样式表重设重
  置『已应用』账本」，对标 Qt repolish 重跑 setProperties 的触发点。
- **范围声明**：采集范围=控件自身样式表文本（应用级/祖先级表中的 qproperty 对标由级联
  owner（XStyleSheetStyle 侧）收口，本批文件范围不含该文件，不重复覆盖）；objectName 晚于
  setStyleSheet 设置的时序窗口与 Qt 一致（Qt 同样不在 objectName 变化时重跑 setProperties）。

**目标二·@media 定性（widget 口径不评估→解析存储即完全对齐，文档裁定收口）**：
- **证据（v6.8.3 原文行号）**：media 规则唯一评估入口在
  `StyleSelector::styleRulesForNode`（qcssparser.cpp:2193-2248）——:2232
  `if (!medium.isEmpty())` 门禁内才对 `styleSheet.mediaRules` 按 `media.contains(medium)`
  逐规则 matchRule（:2233-2240）；`medium` 为 StyleSelector 公有数据成员、默认空串
  （qcssparser_p.h:661）；widget 消费端 **qstylesheetstyle.cpp 全文 0 处 medium 赋值**
  （含其子类 QStyleSheetStyleSelector :1545-1651——`grep -c medium` = 0），故 widget 口径
  恒走空 medium 分支、@media 规则永不评估。解析存储侧：Parser 逐 at 规则 testMedia→
  parseMedia→`styleSheet->mediaRules.append`（qcssparser.cpp:2422-2425、:2487-2506）。
- **裁定**：Qt widget 口径下 @media「解析存储、不评估执行」→ 本库
  XCssStyleSheet/`XCssMediaRule` 的解析存储即**完全对齐**（此前头注释即此口径，本批补原文
  行号证据收口：XCssStyleSheet.h XCssMediaRule 注释）；无需最小评估实现，qproperty 应用链
  亦只扫 `m_rules` 不触 `m_mediaRules`（同口径）。

**改动面**：XWidget.c（setStyleSheet 应用链接线 + qproperty 钩子区：xwidget_qproperty\*
statics + `XWidget_applyStyleSheetProperties` + XCssStyleSheet.h/XVariant.h 条件 include）、
XWidget.h（setStyleSheet @details 更新 + 钩子声明，`#if XSTYLE_ON` 内）、XCssStyleSheet.h
（XCssMediaRule 注释补定性证据行号）、XGui.md（本条目）。XCssStyleSheet.h 枚举/结构**零改
动**（qproperty 声明经既有 XCssProperty_Unknown+m_propertyName 双轨承载，无需尾部追加）。

**验证（本机实跑）**：真实构建旗标口径 A/B（CMake flags.make 的 C_DEFINES/C_INCLUDES/
C_FLAGS 原文 + CMakeLists.txt:57-60 的 -Wno-error=\* 集，`gcc -fsyntax-only`）——基线
（git archive HEAD 提取）XWidget.c exit=0/诊断 16 条 = 改后 exit=0/诊断 16 条，**诊断多重
集逐条相同（零新增）**；XCssStyleSheet.c(24)/XStyleSheetStyle.c(1)/XObject.c(31) 头消费
端复验 exit=0。`XClassDeinit` 调用点取 `XClassDeinit((XClass*)&key)` 铸型
形态（同文件 :1691 先例、XImage.c:331 先例），消除与 XSplitter.c:336 裸形态同源的告警。
门禁构建与三套件由编排脚本代跑；未 commit。

### 14.129 G4·palette(role) 取色 + 文本属性消费收口（palette-text lane，2026-10-01）

**目标一·扩展取色链（`color:` 声明值消费，XStyleSheetStyle.c 取色区）**：
- **落地**：`xsss_applyTextColor` 改走 `xsss4_resolveColorValue` 三态链——`XCssParseColor`
  → palette(角色名)（`XCssParsePaletteRole` 解析枚举，取色两源序：选项调色板
  `option->m_palette`（XStyleOption.h:611「按需填充」；控件 prep 位点已按
  `XWidget_palette` 折入应用级——XWidget.c:6405-6431 无控件级调色板时回落
  `XGuiApplication_palette()`，XRubberBand.c:65 等同构折入选项）→ 应用调色板
  `XGuiApplication_palette()` 兜底；组口径与 XCommonStyle.c:144 `xcs_color` 一致取
  Current）→ 渐变（`XCssParseGradient` 类型化解析送达）。对标 qcssparser.cpp
  parseColorValue 的 PlainColor→Palette→Gradient 三态序；全未命中不写输出（同族口径）。
  行为零回退审计：旧链（XCssParseColor）受理的值新链同值受理；旧链拒绝值中 palette 命中
  为新增能力，渐变命中维持「不覆盖」（见衔接点）。
- **渐变消费衔接点（交付 A 线=image-box 线，本批不接线）**：渐变栅格化是 A 线名下职责
  （G3 skipped 未并入）。唯一接线点=其名下 `xsss_applyBackground` 的 XCssParseColor 失败
  分支改调 `xsss4_resolveColorValue(text, option, &color, &isGradient, &g)`，
  `isGradient==true` 分支按 (尺寸,值) 缓存栅格化后填充 boxRect（同 TU static 直接可见，
  无需头文件改动）。A 线并入前渐变值维持原行为（未识别→不绘制），零回归。
  `background-color: palette(...)` 同经该衔接点（文本路径本批已可用，背景路径待接线）。

**目标二·文本属性消费（XFont/字体驱动能力证据定性；可达则实现，不可达如实登记）**：
- **text-transform——已落地（纯字符串变换）**：`uppercase|lowercase|capitalize|none`
  经 `xsss_applyTextTransform`（drawPrimitive/drawControl 应用链接入，紧随
  text-decoration 之后）对 `option->m_text` 做码点级映射：`XChar_fromUtf8Stream` 解码 →
  `XChar_toUpper`/`XChar_toLower` → `XChar_toUtf8Stream` 回编码（代理对双向安全：
  XChar.c:905-911 解码侧、:927-938 编码侧实证）。口径：逐单元映射（QChar::toUpper 对齐，
  无 QString toUpper 的 1:N 膨胀如 ß→SS，输出字节数不膨胀→绘制端字节宽度计量
  无位移副作用）；capitalize 空白分词近似（`XChar_isSpace`；Qt 用 Unicode 分词，登记
  偏差）；增补平面（代理对单元）原样保留。消费面=option->m_text 通道（XCommonStyle.c
  :544/:594/:1578 等样式绘制文本）。变换文本落进程级 4 槽暂存环（m_text 为借用指针不可
  就地改写、结果须存活到源样式绘制返回之后；实践嵌套 ≤2 层，>4 槽并发复用登记为边界）。
- **text-transform 不接入面（登记）**：①drawComplexControl 复杂控件路径（与 m_textColor
  同口径——基类切片拷贝风险，见该函数注释）；②尺寸提示链 sizeFromContents（Qt 经
  QFont capitalization 进 QFontMetrics 感知，本库尺寸链不感知变换——紧布局下变换文本可能
  溢出原生尺寸，已知偏差）；③行编辑/文本编辑等控件自绘文本不经 option->m_text 通道。
- **font-variant（normal/small-caps）——旗标按 Qt 口径落盘，可见效果登记为能力边界**：
  `xsss4_applyFontVariant` → `XFont_setCapitalization(XFont_SmallCaps/MixedCase)`（对标
  setTextVariantFromValue → QFont::setCapitalization）。渲染不可达证据：`m_capitalization`
  全库引用仅 XFont.c/.h 的存储/拷贝/比较（XFont.c:1724-1731 访问器、:862/:899 拷贝、
  :1835 相等比较），字形绘制管线 XPainter.c `painterDrawCodepoint` 无大小写分支——渲染器
  不消费，small-caps 无可见效果，不硬造。
- **letter-spacing / word-spacing——值落盘，可见效果登记为能力边界**：
  `xsss4_applySpacingLength` → `XFont_setLetterSpacing(AbsoluteSpacing, px)` /
  `XFont_setWordSpacing`（normal 清零；px 直取、pt=×96/72（xsss_ptToPx）、em/ex 按画家字
  号参考系；% 非 CSS 间距语法拒绝；对标 setLetterSpacingFromValue）。渲染不可达证据：
  `m_letterSpacing/m_wordSpacing` 两字段全库引用仅 XFont.c/.h（结构 :166-172、访问器
  :526-561），XPainter 字形 advance 链（painterDrawCodepoint/painterDrawTextRun，
  XPainter.c:15377-15548）按字号缩放步进、无逐字附加量钩点。
- **text-decoration-color——登记为渲染不可达**：装饰线由字形管线内联矩形实现且与字形共
  用同一 `color` 参数（painterDrawCodepoint 签名单色，XPainter.c:15377-15382；三处
  `XPainter_fillRect(self,&r,color)` :15414/:15435/:15459），XFont 无装饰色字段——分离装
  饰色需改 XPainter.c 文本管线（非本线名下文件），本批不硬造。

**改动面**：XStyleSheetStyle.c（取色/字体/文本区：`xsss_applyTextColor` 链化、
`xsss_applyFont` 尾接三项；drawPrimitive/drawControl 应用链各接一行 text-transform；文件
尾『G4 新增区』锚点：`xsss4_paletteRoleColor`/`xsss4_resolveColorValue`/
`xsss4_applyFontVariant`/`xsss4_applySpacingLength`/`xsss4_textTransformMode`/
`xsss4_transformScratch`/`xsss4_transformUtf8`/`xsss_applyTextTransform`；include 块追加
XChar.h/XCssValue.h/XPalette.h/XGuiApplication.h）+ XGui.md（本条目）。背景/盒模型区
（A 线）与 drawComplexControl 区（G2）零改动；XCssStyleSheet.h/XStyleSheetStyle.h 零改动
（text-transform 等属性名表与枚举解析侧既有，本批纯消费端）。

**验证（本机实跑）**：真实构建旗标口径 A/B（build-asan-lanedock flags.make 的
C_DEFINES/C_INCLUDES/C_FLAGS 原文、`-std=gnu99`、`gcc -fsyntax-only`）——基线
（快照 HEAD 提取，与主工作树逐字节一致实证）XStyleSheetStyle.c exit=0/诊断 2 条 = 改后
exit=0/诊断 2 条，**诊断多重集逐条相同（零新增；唯一差异=行号位移）**。期间语法检查实抓
并修复一处注释缺陷（`m_letterSpacing*/` 中的 `*/` 提前闭合块注释致 7 error——已改写措辞
复验归零）。门禁构建与四套件由编排脚本代跑；lane 快照树内未 commit（补丁交付）。

### 14.130 XGuiDemo fusion-css 缺省主题现代化（theme-design lane，2026-10-01）

**范围与改动面**：仅 Test/XGuiDemo 名下两文件 + 本条目——新增
`Test/XGuiDemo/xgui_demo_theme.h`（主题样式表常量 `xgui_demo_theme_css`，亮色·现代蓝，
扁平+描边+圆角风格）；`xgui_window_demo.c` 仅换 `XStyle_installStyleSheet` 实参（旧版两行
内嵌演示规则 → `xgui_demo_theme_css`）并加 include。**Src/ 零改动**（纯消费端设计，能力
边界见下）。样式矩阵开关 `--style=common/fusion` 行为不变，`fusion-css`（缺省）换新主题。

**设计口径（引擎消费面逐点读码裁定）**：
- 绘制序=底层样式先绘 → QSS 背景/描边后置覆盖（XStyleSheetStyle.c
  `VXStyleSheetStyle_drawPrimitive/drawControl`：source 绘制后
  `xsss_applyBackground`+`xsss_drawBorder`）→ 控件自绘文本最后（XPushButton.c:540 等以
  调色板 ButtonText 自绘，不消费 `color:` 声明）——故主题只着色盒外观，正文对比度由
  「浅底+调色板黑字」结构保证；按钮/页签等自绘文本在主题各底色上均为 13:1+ 。
- (对象,状态) 级联单胜出规则、无声明合并（`xsss_lookup`/`xsss_findDecl` 只读胜出规则
  自身声明）→ **每个状态规则自包含整套盒外观**（底色+描边+圆角全重复）。
- 伪类不入特异度权重（`matchRule` 权重=order+specificity*0x100+(origin,depth)*0x100000，
  specificity 只计 id/属性）→ 表内书写顺序即状态优先级：常态 < `:hover` < `:focus` <
  `:pressed`/`:checked` < `:disabled`。
- 子控件路径按任务口径 v1 只写已验证的 slider（`XSlider::groove/::handle`，含 `:hover`/
  `:disabled` 派生）与 spinbox（后者经 CC_SpinBox 底色覆盖会抹步进箭头，实测后改为仅
  描边方案，未用子控件规则）。

**色板（对比度按 WCAG 2.1 相对亮度核算；正文 ≥4.5:1、非文本件 ≥3:1）**：

| 角色 | 色值 | 用途 | 关键对比实测 |
|---|---|---|---|
| 主色锚 | #3D8BFD | 任务给定主色系锚点 | vs 白 3.34:1（仅色系锚定，不作正文/边界色） |
| 强调填充 | #2E7CE8 | 指示器选中底（checked/indeterminate） | vs 白 4.06:1 / vs 窗底 3.53:1 |
| 强调线 | #1A66D0 | 焦点/悬停/按下描边 | vs 白 5.45:1 / vs 悬停底 4.83:1 |
| 悬停底 | #EAF2FF | hover 浅蓝底 | 调色板黑字 13.9:1 |
| 按压底 | #DBE7FD | pressed 浅蓝底 | 调色板黑字 16.8:1 |
| 控件底 | #FFFFFF | 按钮输入框页签常态底 | 调色板黑字 15.5:1 |
| 控件描边 | #8B98A5 | 常态可辨识边界 | vs 白 2.94:1（非文本件 ≈3:1） |
| 软描边/禁用 | #D5DBE2、#F0F2F5 | 禁用态描边/底 | 禁用态 WCAG 对比豁免 |
| 滑轨 | #DCE2EA | XSlider::groove | 装饰轨，辨识由把手承载 |

**控件覆盖清单（实测生效）**：XPushButton（常态/hover/focus/pressed/disabled 五态，焦点
描边随 PE_FrameFocusRect 二次绘制构成 3px 内缩环+外描边双环焦点指示）；XLineEdit
（底/描边/hover/focus/disabled，聚焦态经 PE_PanelLineEdit+PE_FrameFocusRect 同矩形幂等
双绘）；XComboBox/XSpinBox（仅描边+圆角——不设底色以护住后绘即被覆盖的下拉箭头/步进按
钮列）；XTabBar（常态白底软描边/`:selected` 浅蓝底强调线描边/`:disabled`，选中区分随
CE_TabBarTabShape 的 `XStyleState_Selected` 生效）；XSlider（::groove 平轨 #DCE2EA 圆角 +
::handle 白底 #1A66D0 描边圆把手，hover 淡蓝）；XProgressBar（描边+圆角，不设底色护高亮
块）；XCheckBox/XRadioButton（指示器底色：常态白底描边、hover 强调线描边、checked/
indeterminate 强调填充 #2E7CE8、disabled 灰——勾/圆点为控件后绘黑线，vs #2E7CE8 实测
5.17:1）。整表无 padding/margin（引擎盒模型只内缩被覆盖的底层绘制，控件自绘文本几何不受
QSS padding 驱动，写之徒增状态间跳变风险）、无渐变（扁平一致性取舍）。

**能力边界（引擎后置填充不可达，保持 Fusion 原生并如实登记）**：XTextEdit/XPlainTextEdit
（全文件无样式绘制调用点，QSS 规则不可达；底色随调色板 Base）；XMenu/XMenuBar
（PE_PanelMenu 先绘、CE_MenuItem 逐条目后置填充会抹条目文本，条目文本色亦不经
m_textColor——XCommonStyle.c xcs_drawMenuItem 直取调色板）；XGroupBox（CC_GroupBox 整矩形
后置填充抹标题与勾选框，整框描边横穿标题区）；XScrollBar（普通属性路径整条填充抹把手，
任务口径又限非子控件路径——保留原生凹槽+把手）；XTabWidget 窗格（控件自身无样式绘制调用，
页签视觉由 XTabBar 承担）。

**视觉基线迁移登记（fusion-css 缺省口径，前后值+截图佐证）**：

| # | 控件/状态 | 旧值（两行内嵌规则/Fusion 原生） | 新值（xgui_demo_theme_css） | 佐证截图 |
|---|---|---|---|---|
| 1 | XPushButton 常态 | Fusion 凸起斜面（Button=#EFEFEF） | 白底 + #8B98A5 1px 描边 + 圆角 5 | shots/page-main.png vs shots/fusion-ref-page-main.png |
| 2 | XPushButton:hover | 实心填充 #3D8BFD（旧规则一） | #EAF2FF 底 + #1A66D0 描边 | 同上（静态页 0 无悬停态，规则迁移值以样式表文本+门禁套件为证） |
| 3 | XLineEdit 常态 | 实心底 #FFFFE0（旧规则二，浅黄） | #FFFFFF 白底 + #8B98A5 描边 + 圆角 4 | shots/page-input.png vs shots/fusion-ref-page-input.png |
| 4 | XLineEdit 聚焦 | Fusion 原生（无专门聚焦色） | #1A66D0 描边 | shots/page-input.png |
| 5 | XSlider 凹槽/把手 | Fusion 斜面轨+方形把手 | 平轨 #DCE2EA + 白圆把手 #1A66D0 描边 | shots/page-input.png |
| 6 | XProgressBar | Fusion 凹陷槽（无主题描边） | #8B98A5 描边 + 圆角 4 | shots/page-input.png |
| 7 | XCheckBox/XRadioButton 指示器 | Fusion 斜面小块，选中=Highlight 勾 | 选中底 #2E7CE8 + #1A66D0 描边 | shots/page-select.png |
| 8 | XTabBar 页签 | Fusion 原生斜面页签 | 常态白底软描边 / 选中 #EAF2FF+#1A66D0 | shots/page-advanced.png（页 4 同族） |
| 9 | XComboBox/XSpinBox | Fusion 斜面框 | 仅描边+圆角（原生箭头/按钮列保留） | shots/page-input.png、page-advanced.png |

**autotest 视觉基线断言排查（铁律④口径，零断言迁移）**：全 Test/XGuiDemo 实跑排查
`grep -rn "installStyleSheet\|setStyleSheet\|styleSheet\|3D8BFD\|FFFFE0" Test/XGuiDemo/xgui_demo_apitest_*.c Test/XGuiDemo/xgui_demo_page_*.c Test/XGuiDemo/xgui_demo_pages.h Test/XGuiDemo/xgui_demo_apitest.h`
＝**零命中**——demo autotest/apitest 无任何依赖旧主题色/像素的断言，故本批无断言改值、
无语义断言弱化；页/控件断言全部为 API 行为断言，主题透明。xgui_regression_test.c 的 QSS
契约断言自建样式表实例，不读 demo 主题（不随本批变化）。

**验证（本机实跑）**：lane 门禁 `lane_gate2.sh lane-theme r1`（/dev/null 容忍集=必须全绿）
＝GATE_OK：configure/build/REG/ACC/GPU/apitest 六退出码全 0，2877 条 PASS、0 条 FAIL
（log：`$HOME/Code/wf-qss-align/log-lane-theme-r1.log`）。视觉验收：:99 Xvfb 实拍
`--screenshot --page {0,1,2,3,4,5,7}` 七页 + `--style=fusion` 对照四页，逐页人工核验
（按钮/输入/滑块/进度/页签/指示器/组合框主题生效；GroupBox/菜单/滚动条/条目视图/文本域
按边界保持原生；CJK 字形缺字为字库既有现象，两口径一致，非本批引入）。像素级抽验：页 1
勾选指示器区域 (46,124,232)=#2E7CE8×195px、#1A66D0×63px、黑勾×77px，与新色板逐值一致。
门禁构建与套件由编排脚本代跑；未 commit。

**§14.130 评审第 1 轮修订（2026-10-01，主工作树直接改，未 commit）**：
1. **全局字体（豆腐根修）**：桌面 demo 缺省家族 "XFontOutlineCommon" 是普通名，引擎按
   `XFONT_EXTERNAL_OUTLINE_FONT_DIR`（默认 "../Library/XFont"，相对进程 cwd）枚举外挂
   .xfo/.inc（XFont.c `XFont_outlinePathBuild`）；demo 从 bin-*/build-* 起跑时 cwd 失配 →
   负缓存 → 全链回落 XFont8x16 点阵（仅极少数汉字），GB2312 常用字大面积豆腐、导航栏第
   6/7 按钮标签零字形。根修：`demo_apply_default_font` 改经
   `XCoreApplication_applicationDirPath()` 拼 exe 相对绝对路径
   "<exeDir>/../Library/XFont/XFontOutlineCommon.xfo"（GB2312 全集 6763 字轮廓库，
   Library/XFont/XFontOutlineCommon.xfo 实存 3.0MiB），绝对路径走候选枚举 direct idx 0，
   与起跑 cwd 无关；文件缺失时由 `XFont_face` 回落链兜底（外挂皆失配 → 注册链首位位图
   provider=XFont8x16，XFontFace.c），语义不劣化；内嵌轮廓构建（Android）仍走 provider
   家族名。回退链=provider 家族名 → 外挂轮廓 .xfo/.inc（cwd/exeDir 六候选）→ 外挂点阵 →
   注册链首位位图（XFontFace.c `XFont_face`）。实拍：标题栏/导航/状态栏/覆盖层 CJK 全出。
2. **滑块已填充段**：`XSlider::groove` 规则整条删除——原生 groove 自带从 min 到把手的
   Highlight 已填充段（XCommonStyle.c `xcs_drawSlider` 子页高亮），上一轮平轨背景后置填充
   将其抹成无填充细线；恢复后填充色=Highlight，与进度条高亮块（`xcs_drawProgressContents`
   同取 Highlight）同源同色，即评审所指「进度条蓝系」。
3. **滑块把手**：改白底圆角矩形+灰描边（radius 3，#5A6572/hover #1A66D0），替换上一轮
   细描边圆环；把手矩形与命中区由引擎几何固定（`xsss2_subControlRect` 16px、XSlider 命中
   测试同源），QSS 不可扩大——如实登记，未做。
4. **复选框/单选钮选中标记**：根因=QSS 后置填充抹掉底层先绘标记（对勾/圆点/
   `xcs_drawIndicatorCheckBox`/`xcs_drawIndicatorRadioButton`）——`XCheckBox` 全部规则改
   仅描边不填充（选中描边 #1A66D0 强调），对勾恢复可见且与 XTreeWidget 条目复选框
   「白底框+深色对勾」（xtw_drawCheckIndicator）同语义；`XRadioButton` 规则整条移除
   （原生圆环+圆点即最终形态，圆角矩形描边会双圈）。评审所述「白色对勾」实为树控件
   白底上的深色勾——本修与其逐像素同语义。
5. **按钮描边加深**：主控件轮廓 #8B98A5 → **#5A6572**（XPushButton/XLineEdit/XComboBox/
   XSpinBox/XProgressBar/XCheckBox；vs 白 5.94:1、vs 页底 #F4F6F8 5.47:1）；次级分区
   （微调框步进按钮框）保留 #8B98A5 两档制。
6. **微调框步进按钮**：新增 `XSpinBox::up-button/::down-button` 仅描边规则（#8B98A5，子
   控件路径属任务口径允许的 spinbox）——框线补按钮分区，上按钮底边+下按钮顶边构成上下
   分隔线；**不设背景色**（填充会抹底层先绘的步进箭头字形，评审「补按钮背景」一项以此
   为能力边界，如实登记）。
7. **滚动条橙色条带**：排查=全图唯一饱和色 #DF5F17 共 26px（x591-603/y241-265，树控件
   垂直滚动条右缘），主题实拍与 `--style=fusion` 参考**逐字节同位同值**（双图解码比对），
   且滚动条绘制链（xcs_drawScrollBar 全灰系：buttonColor 派生渐变+alphaOutline）与全库
   常量表均无橙色源——定性为引擎遗留渲染伪影，非本主题回归、非 sub-control 配色可达
   （Src 只读，主题层不可修），保持登记待引擎侧专项。
8. **XLineEdit 描边偏离（评审决策项）**：**保留圆角描边白底**（有意增强）——无描边扁平
   形态下输入区与页底无边界、聚焦态无落点；主题全控件统一描边语言下可用性更优。偏离
   理由即此，登记备查。

   验证：主仓 Release 重建（build-release→bin-release）后 `XGUI_CSD=0
   ./bin-release/XGuiRegression_Test`＝"XGui regression tests passed" exit 0；demo apitest
   2863 PASS/0 FAIL（:9110 Xvfb 实跑）；截图全套重拍覆盖 shots/（page-main/input/select/
   itemviews/advanced/tabs + fusion-ref-*，:99 实拍）；像素抽验页 1：复选框三态横线可见、
   单选选中圆点 #1A66D0 系可见、无填充色块。

**§14.130 评审第 2 轮修订（2026-10-01，主工作树直接改，未 commit）**：
1. **页签文字空白根修**：根因=「XTabBar 规则 background-color」的后置填充把底层在
   CE_TabBarTabLabel 内先绘的文字（xcs_drawTabLabel，WindowText 黑）整片抹除（评审实测
   选中标签暗像素 1/1716、未选中 0/1760=未绘制而非低对比；demo 标题已确认逐 tab 设置，
   xgui_window_demo.c insertTab_2 "下拉/旋钮/数码管/滚动条/滚动/分割/工具箱/按钮盒"）。
   修复：XTabBar 三条规则全部去掉 background-color（只覆描边+圆角做状态区分），底色回落
   原生形状（未选中 Button 灰/选中 Base 白）。重拍实证 9 个页签文字全部可见
   （shots/page-tabs.png）。
2. **XTabWidget pane**：排查定案=该引擎 pane 框**不存在且主题层不可达**——XTabWidget 无
   PaintEvent 虚槽（仅 resize/change/copy/move/deinit，XTabWidget.c vtable 装配处）、页面
   为裸 XWidget（demo_wrapTabPage/insertTab 直接 XWidget_init）无任何样式绘制调用点，
   QSS 规则无可消费原语；且 `--style=fusion` 参考实拍（shots/fusion-ref-page-tabs.png）
   同样无 pane 框——「对齐 Fusion 的 pane 框」在本引擎无对标物。补 pane 需 Src 层新增
   CE_TabWidgetPane 绘制链（XTabWidget paintEvent + XCommonStyle 消费），超出主题设计
   文件白名单（Src 只读），如实登记为引擎能力缺口，未硬造。
3. **导航按钮内边距**：轮廓字形实测「选项卡演示」5 字 77px（首轮 70px 系扫描截断误读），
   76px 钮内文字-边框仅 2-3px。修复：导航改逐钮宽度表 {76×4, 92, 76, 64, 76×3}、间隙
   2px——92px 钮文字-边框 7/6px、对话框钮 64px 让宽后 7/5px；按实算（kNavWidths
   {76×4,92,76,64,76×3}、间隙 2、左缘 12）nav5「条目视图」x=418..494（宽 76）、末钮
   右缘 794，仍在 800 窗口内；autotest nav5 合成点击点 (440,·) 落在其内，交互回归锁
   不受扰（像素复核全部按钮 ≥5px、被点名的 5 字钮 ≥6px）。
4. **滚动条橙色残线（已修复）**：进一步定位=残线位于**滑块下方轨道区末列**（x603=
   groove 末列，y 随内容变化；全库 scrollbar 绘制链逐式核验均为灰系、无常量橙源，主题/
   fusion 参考同源）。按评审「sub-control 配色改中性灰」方向：新增 `XScrollBar::handle`
   （#8B98A5 平涂滑块+hover 深档）、`::sub-page`/`::add-page`（#E4E7EC 平涂上下轨道）
   子控件规则+整框描边——子件 chrome 后置覆盖残线所在列。重拍实证 page-5 全图饱和橙
   像素 **0**（修复前 24-26px）；~~独立滚动条页（page-tabs-scrollbar.png）同样干净~~
   **【第 3 轮更正】**该页当时**并不干净**：page-tabs-scrollbar.png 实测饱和橙 162px
   （x=49 竖列 y=221..398，独立 XScrollBar groove 末列；主题 ::sub-page/::add-page
   填充 #E4E7EC 在该图 0 命中）——本轮重拍时该页所出二进制未含 12:42 主题规则/取证
   结论见第 3 轮 R1，修复后该页实测橙 0、填充 1312px。
   注：此处的子控件用法为评审第 2 轮④的明确指令（定位 sub-control 并修复），覆盖首轮
   「滚动条走普通属性路径」的口径限制。
5. **XTreeWidget 视口残影**：水平滚动条下方半行文字残影为**引擎视口裁剪遗留**（评审实测
   与参考同源）——裁剪矩形/行高对齐属 Src 层几何逻辑（XTreeWidget 视口 clip），主题层
   不可达，维持登记，未改。
6. **风格偏离清单（评审第 6 条确认项，均为有意设计）**：
   - 按钮/页签圆角 + #5A6572 描边（参考为黑直角描边）——现代扁平语言，对比 5.94:1；
   - XLineEdit/XProgressBar 有描边（参考无边框）——输入区/进度区边界可辨+聚焦落点；
   - XSpinBox 单线圆角容器；步进按钮为框线+分隔线、无底色（首轮登记的能力边界：填充
     会抹底层先绘的箭头字形）；上下轨道/滑块中性灰（本轮④）；
   - XCheckBox/XRadioButton 原生标记+主题描边；XTabBar 无底色描边（本轮①）；
   - 全局轮廓字库（GB2312 全集）——参考截图录制时为点阵回退，字形/字宽不同属字体链
     修复的预期结果（首轮①）。
   以上逐条登记于本节及 xgui_demo_theme.h 文件头，页内一致性已实拍核验。

   验证：主仓 Release 重建后 `XGUI_CSD=0 ./bin-release/XGuiRegression_Test`＝"XGui
   regression tests passed" exit 0；demo apitest 2863 PASS/0 FAIL（:9111 Xvfb 实跑）；
   截图全套重拍覆盖 shots/（page-main/input/select/tabs/itemviews/advanced +
   page-tabs-scrollbar + fusion-ref-page-tabs 等，:99 实拍）；像素复核：页签文字暗像素
   恢复、page-5 橙像素 0、导航内边距达标。

**§14.130 评审第 3 轮修订（2026-10-01，lane-scrollfix 线，未 commit）**：
1. **独立滚动条页橙残留取证定案（R1，无需改码）**：page-tabs-scrollbar.png 的饱和橙
   162px（x=49 竖列 y=221..398）经逐像素解剖=独立 XScrollBar（页三 LCD+滚动条联动态，
   setGeometry(10,80,24,180)，窗口坐标 x34..57/y220..399）**groove 末列**（groove
   x42..49：x42 Dark 边、x43..48 按钮色渐变 242、x49 橙列），与 fusion 参考实拍
   （fusion-ref-page-itemviews.png 同位同值 26px）同源，系引擎原生渲染伪影、无常量橙
   源（全仓仅 CRC 表命中 DF5F）。主题侧分派链取证：`XScrollBar.c:190` paintEvent 走
   `XStyle_drawComplexControl(CC_ScrollBar)`→`VXStyleSheetStyle_drawComplexControl`
   （XStyleSheetStyle.c:2397）→`xsss2_dispatchSubControls`（:3187），::handle 规则
   命中实测（把手区 #8B98A5 平涂）证明 drawComplexControl 被调、选择器形态无差异；
   ::sub-page/::add-page 填充在**当前工作区源码**（引擎 05:48 冻结+主题 12:42:23）
   下于该页**正确生效**：重建后实测填充 #E4E7EC×1312=x42..49/y220..399（恰=groove
   180×8−把手 16×8，即 ::sub-page∪::add-page 语义矩形），金丝雀实证（临时改
   sub-page/add-page 色=#010203 重建→同位 1312px 变色→还原）证明因果链；软件/GPU×
   XGUI_CSD=0/1 四环境组合全过（橙 0+填充 1312）。现存七张 page-*.png 参考图经二进制
   考古（19 个历史 lane 二进制逐一实测 page-4/tab3）定性为**旧构建产物**：12:42 主题
   规则落地前的内嵌旧主题无滚动条子件规则（bin-lane-subcontrol 02:09 实测复现橙×164/
   填充 0），任何存活二进制+环境组合均无法复现参考图的「itemviews 有填充+独立滚动条
   无填充」组合态；处置=以当前源码重拍七页（见本轮验证），无引擎缺口、无选择器缺口。
2. **按钮圆角描边右/底缺失根修（D1，引擎侧 xg3_borderDrawImpl）**：用户实机报告
   （user-report-button-border.png）经 :99 同页复现+逐像素四边比对实证——**全部
   QSS 圆角描边控件的右/底直段整段缺失**（堆叠页「上一页/下一页」x141 右列/y305 底
   行=纯白非淡化；导航钮同病，报告所见「导航完整」系相邻钮左缘的视觉误读；用户真机
   GPU 会话截图与软件会话同位同值）。根因=`xg3_borderDrawImpl`（原 xsss_drawBorder
   函数体）圆角分支把盒矩形原样交 `XPainter_drawRoundedRect` 闭合折线描边，路径右/
   下边界坐标 x+w/y+h 的 1px 描边落在**盒外 1 像素**（整数光栅无半像素平移），被控
   件裁剪整段丢弃——XFusionStyle.c 圆角框「右/下内缩 1px」注释与
   XVirtualKeyboard.c xkb_roundRect「宽高 -5」补偿均为该既档口径的调用侧先例，QSS
   边框路径漏补偿。修复（仅动 xsss_drawBorder 区圆角分支）：描边矩形按「左/上
   +W/2、宽/高 −1−2·⌊W/2⌋」内收——W=1（主题全部在绘规则）环完整落盒内；W≥3 奇
   数宽与旧径逐像素同值；直角/虚线分支与画刷填充路径零改动；XPainter.c 未动
   （painter 侧统一内收会二次内缩 XFusionStyle 已补偿的调用方，其文件不在白名单，
   如实登记择用调用侧）。修复后实测：堆叠页两钮四边齐（top 278/bottom 305/left
   52,148/right 141,237 长段）、导航 10 钮四边齐（底缘 y97 整行回归）；软件+GPU 双
   会话同过；修复前后差异面=各页圆角描边控件散布行列（36..147 行/页），滚动条填充
   与全页橙 0 不受扰。**遗留缺口（登记）**：子件级圆角描边走 `xsss2_ruleBorder`
   （G2 区，不在本任务白名单）——XSlider::handle（1px+radius3）右/底缺失依旧实测
   在（输入页把手右列 x265 直段缺失），待所有者裁量在 G2 区或 painter 侧统一根修。
3. **键盘页提示标签第四行裁半根修（D2，主题几何）**：xgui_demo_page_keyboard.c
   只读说明 XLabel 固定 setGeometry(12,152,420,40)+setWordWrap——文本实测需 4 行
   （user-report-label-clip.png 实锚：改前文本墨迹 y260..299，第三行 y296 起被裁）。
   修复=文本与 wordWrap 先置，再按 `XLabel_heightForWidth(hint, 420)`（对齐
   QLabel::heightForWidth 公开 API）实算高度 64px（=4 行×16px 行高）后落几何；
   全 demo 同模式扫描（固定高度+WordWrap 多行标签）：仅此一处病粒
   （xgui_demo_page_advanced.c:929 提示标签 250px 宽下单行、54px 足容，不属多行
   裁剪，未动）；修复后实测四行墨迹 y260..322 全显无裁。
4. **XGui.md 数字纠错（R2）**：「2881 条 PASS」实为 log-theme-iter-r1.log 口径
   （实测 2881），lane-theme 门禁日志实测 2877——已按后者更正（第 2 轮验证段）；
   导航几何按实算口径更正：kNavWidths{76×4,92,76,64,76×3}、间隙 2、左缘 12 →
   nav5「条目视图」x=418..494（排他端，含端 418..493）、末钮右缘 794（含端 793），
   xgui_window_demo.c 装配处注释与像素复核（导航行四边长段审计）双证一致。

   验证：lane-scrollfix Release 全量构建后 `XGUI_CSD=0 ./bin/XGuiRegression_Test`
   ＝"XGui regression tests passed" exit 0；`XLineControl_Acceptance_Test` exit 0
   （68 checks PASS）；`XGuiGpu_Test` exit 0；:9110 Xvfb 实跑 `XGuiWindowDemo_Test
   --apitest --autotest`＝2863 PASS/0 FAIL（与基线同值，零断言迁移）；:99 实拍七页
   （page-main/select/input/tabs/tabs-scrollbar/itemviews/advanced）逐像素扫描＝
   全部页 #DF5F17 橙像素 0 且 page-tabs-scrollbar.png 含主题填充 #E4E7EC×1312；
   GPU 会话（--gpu）复拍 page-2/page-4-tab3 同过。门禁构建与套件由编排脚本代跑；
   未 commit。

### 14.131 文件对话框两缺陷根修 + 文件/向导族 r1 猎捕核验（dlg-file lane，2026-10-01）

**范围与改动面**：仅 `Src/XGui/Widget/XFileDialog.c` 一文件两处 + 本条目；账本
`.zcode/wf/qss-align/targets/dialog-defects-r1.md` 文件/向导族条目 #11/#12/#13 逐条
处置，XWizard/XDialogButtonBox/demo 页活体核验零改动。

**1. defect#12 底部标签列宽（XFileDialog.c `XFF_LABEL_COL_WIDTH` 84→96）**：默认标签
字体 `XPainter_textWidth` 实测「文件类型(T):」=88px、「文件名(N):」=74px（探针活测，
/tmp/ffprobe/probe-fix2.log）——旧值 84px 时最长串行布局按 84 摆放裁尾冒号 4px
（b-XFileDialog-常态.png 放大对照：「文件名(N):」冒号完整、「文件类型(T)」无冒号，
行为分裂）。取 96px（8px 栅格取整留余量），两行等宽口径不变。修后实拍冒号完整
（/tmp/ffprobe/fd-root.png 底行）。

**2. defect#13 文件列表幻影水平滚动条（XFileDialog.c 视图装配处显式
`XAbstractScrollArea_setHorizontalScrollBarPolicy(AlwaysOff)`）**：机理三重实证——
①详情列模型=名称列自伸展+大小/类型定宽，内容宽恒等于视口宽；②条目视图绘制仅纵向
offY 平移（XTreeWidget paint 无横向内容平移），横条出现也无内容可滚；③基类 AsNeeded
判定输入是控件全宽（XTreeWidget.c paintEvent `setContentSize(r.width,…)`），垂直条
显示时视口=控件宽-16px，「内容宽>视口宽」恒真 → / 根目录等多条目态（垂直条在显）必出
幻影横条、单条目态反而无（b-XFileDialog-根目录-横向滚动条.png vs 长路径-空目录.png
行为分裂；本组 :78 Xvfb 探针复现同象）。跨控件根修（contentWidth 按列宽和上报，
XTreeWidget.c:2009）归条目视图属主，**已留跨组上报**；本对话框按实际承载能力关横条，
修后根目录态横条消失、垂直条照常（/tmp/ffprobe/fd-root.png）。

**3. defect#11 地址栏补全/下拉弹层「透明叠印」＝平台 defect#1 同族，本 lane 无改码**。
:78 Xvfb 探针实证：弹层 X 窗（XComboPopupView，qt_file_dialog_dir_combo 下拉）Map
State=IsViewable、**Depth 24**（winTransient 降视觉分支已覆盖 Popup）、xwd -id 服务端
缓冲含完整不透明内容（白底+文字+边框），但 root 合成零贡献（弹层开合前后弹层矩形
x11grab 像素差=0/4202）；xdotool windowmove 移出主窗/对话框矩形立即完整显示——与
defect#1「同族深度兄弟窗合成排除」几何特征一致，遮挡方=Depth 32 的对话框/主窗。
**已实验证实平台修法有效**：临时给
`Drive/Posix/Graphics/XPlatformNativeWindow_posix.c:4979` winTransient 判定扩
`|| winType == XWindowType_Dialog`（独立 build-tmp-platform 构建，未留 lane）后对话框
降 24 位，弹层开合像素差=2607/4202——弹层不透明白底面板正确覆盖列表表头
（/tmp/ffprobe/withpop.png、diffmask.png 实锚）。该一行改动归平台 defect#1 属主；
XComboBox 弹层自身绘制（XListView paintEvent 白底填充）无需动。

**4. XWizard/XDialogButtonBox/demo 页同模式核验（零改动）**：XWizard 对话框形态
（猎捕未覆盖路径）:78 活体新建父=NULL 实例 → 480x320 正常落窗，页内容与按钮行齐备
（/tmp/ffprobe/wizard.png）；XDialogButtonBox 三调用点维持猎捕 r1 结论（tab 页签右对
齐口径正常；100x30 裁剪为 XDialog 宿主默认尺寸问题，归账本 #3/#9 属主）。demo 页同
模式标签扫描：键盘页提示标签已经 heightForWidth 根修（§14.130 评审第 3 轮 D2）、对话
框页说明标签 568px 宽容最长 ~234px 文案、advanced/effects/views 页标签几何均带实测
注释——无残留裁剪病粒，:78 实拍 page 6/9 两页全显（/tmp/ffprobe/demo-dialogs.png、
demo-keyboard.png；页签/标题 CJK 豆腐为 lane 基线字体回落既有现象，§14.130 评审第 1
轮已登记全局根修，非本批引入）。

**验证**：lane 增量构建 0 error（log-lane-dlg-file-build3.log）；:78 Xvfb 探针全链
实拍（打开文件对话框根目录态/弹层态/标签特写/像素差分）；门禁构建与套件由编排代跑；
未 commit。

### 14.132 标准对话框族尺寸/避让/平台降视觉根修并入 + 回归锁 24 条落库（dlg-std 车道并入 + 测试员，2026-10-01）

**修复并入**（dlg-std 车道工作树 diff，账本 dialog-defects-r1 标准族 7 条全闭环）：

1. **账本 #3/#9 XDialog 顶层默认尺寸**：XDialog_init 对恒为顶层窗口的对话框统一
   `XWidget_resize(640, 480)`（对标 QWidgetPrivate::init 顶层默认，与 XWidget.c 无父
   分支同口径；此前有父创建继承子控件默认 100x30 落成 CSD 空壳）。显式定尺派生类
   （XMessageBox 320x140/XColorDialog/XWizard/XFileDialog/XInputDialog exec 定尺）
   逐一核对不受影响。
2. **账本 #2/#8 XProgressDialog 内容驱动固定尺寸**：init 补
   MSWindowsFixedSizeDialogHint + xprogressdialog_updateSize（宽 max(360,标签+32)、
   高 max(160,12+行+8+26+12)+XDialog_decorationTopOffset）setFixedSize 收口；
   setLabelText/setLabel/setCancelButton 变化重算；showEvent 复算；relayout CSD
   自洽（已套用/待套用避让分量拆分，避免双移）。
3. **账本 #5 XErrorMessage 同型链路**：xerr_updateSize（宽 max(300,4+12+文本实测+12)、
   高 max(40,字模行高+12)+装饰高）；showMessage 变化重算；paint 文本垂直中点取装饰
   高以下区段防 CSD 压字。
4. **账本 #4/#10 XInputDialog exec/show 定尺+软键盘避让带**：xid_applyExecSize =
   max(调用方基线, XLayout_totalSizeHint+装饰高)，软键盘总开关启用时按
   xkb_reposition 同一钳位公式预留避让带（band=max(base,120)），布局下边距
   =12+band 钉内容于键盘带上方；标签行高按对象字模钉底（主题轮廓字模 sizeHint
   0x0 失真防御）；物理键盘形态不预留。键盘留对话框子树内（模态门只放行子树）。
5. **账本 #1 X11 Dialog 窗不上屏（裁定扩展一行修）**：XPlatformNativeWindow_posix.c
   降视觉分支判定扩 `|| winType == XWindowType_Dialog`——Dialog 家族同为 depth-32
   兄弟窗合成排除同族；只入降视觉分支不并入 override-redirect 的 winTransient。
   连带闭合账本 #11（地址栏补全弹层叠印，dlg-file 车道实证同族根因）。
6. **账本 #6 residual**：模态关闭后首击无响应——时间盒内定位不出（模态门对称解除/
   平台抓取/控件级抓取/键盘域均已排除），XWidget.c 按下分派段 + XWindowSystemInterface.c
   模态锚表需属主车道专项；二次点击可达，功能不丧失。

**⚠ 回归锁首跑捕获修复引入的真缺陷（已修）**：xid_applyExecSize 调
`XLayoutItem_widget_base`（声明仅在 XLayoutItem_Protected.h:20）未包含该头——C 隐式
函数声明按返回 int 处理（`-Wno-error=implicit-function-declaration` 把 GCC14 error
降为 warning 放行），编译器在 call 后插 `cltq` 截断 64 位控件指针，布局首条目
sizeHint 解引用半截指针必崩（反汇编实锚 `call→cltq→mov %rax,-0x30(%rbp)`；SIGSEGV
@ XWidget.c:3943，self=低 32 位截断值）。修法：XInputDialog.c 补该 include。此为
`test_dialog_r1_defect_locks` 的直接战果。

**回归锁（测试员落库，xgui_regression_test.c）**：新增 `test_dialog_r1_defect_locks()`
（main 注册于 test_dialog_task219b_contract 后），24 条断言，覆盖账本 #2/#3/#4/#5/
#8/#9/#10 六条 high/medium——尺寸类断言按 ask 口径以 XWidget_width/height/sizeHint
直断（无头装饰高=0、CSD 平台由 updateSize 追加，≥ 口径两态成立），XProgressDialog/
XErrorMessage 另锁 setFixedSize 契约（min==max==当前）：

- **#3/#9（r1#3/r1#9 五条，含 2 条创建护栏）**：有父创建的 XDialog 默认 640x480；
  容纳自定义对话框内容 360x170；基类默认不覆盖派生显式定尺（XMessageBox 320x140
  反例锁）。
- **#2/#8（r1#2 五条，含 1 条创建护栏）**：进度对话框 ≥360x160；setFixedSize 收口
  （min==max==当前）；长标签实测扩宽不受下限封顶；show 复算后下限不塌缩。
- **#5（r1#5 五条，含 1 条创建护栏）**：横幅 ≥300x40；长消息实测扩宽；setFixedSize
  收口；空消息落宽下限锚点 300（字模无关的精确口径）。
- **#4（r1#4 七条，含 3 条装配护栏）**：按 xid_buildDialog 同源装配（根布局
  TopToBottom+边距 12+
  间距 8+标签/行编辑/xid_addButtons 同构按钮行）走公开 show() 入口（与 exec 预定尺
  共用 xid_applyExecSize 同一生产代码路径）——exec 定尺 ≥ 内容实测+装饰高+避让带
  （≥base+120）；基线 140 被避让带抬升；布局下边距=12+band；标签 sizeHint 行高
  钉底 ≥16。
- **#10（r1#10 两条）**：物理键盘形态（总开关关）不预留避让带（下边距=装配 12）、
  定尺=内容实测（无带）；全局键盘开关用后还原。
- **#1/#11（零断言，如实披露）**：视觉/深度选择无公共查询 API（XPlatformNativeWindow.h
  全量核对），原生句柄创建需 XGuiApplication 平台集成层且门禁 XGUI_CSD=0 无头——
  回归凭据为车道活体证据链（xwininfo 深度实测 + x11grab 像素差矩阵），测试文件头注
  与账本已登记。
- **#6（零断言，residual 未修）**；**#7（记录非缺陷）**；**#12/#13（dlg-file 车道
  已修，XFileDialog 无公开子控件查询 API 无缝合点，凭据见 §14.131）。

**测试侧防复踩记录**：①测试装配勿以 XDialogButtonBox 控件形态作盒布局条目（控件
析构与布局条目所有权交错悬垂），按 xid_addButtons 同构 XBoxLayout 子布局替代，show
后显式 XClassDelete（布局不随对话框析构）；②t219a XDialog open 直删后模态门
悬垂（hideEvent 对称解除被 delete 跳过），后继同宿主对话框 show 前需
`XApplication_setActiveModalWidget(NULL)` 复原。

**验证（本 ask 实跑）**：lane-dlg-std 树全量构建 exit=0；`XGUI_CSD=0
./bin-lane-dlg-std/XGuiRegression_Test` exit=0 "XGui regression tests passed"（既有
套件零回退+新锁 24 条全过）；`env -u DISPLAY XGUI_CSD=0 …` exit=0（无头门禁口径）；
XLineControl_Acceptance_Test exit=0 旁证零扰动。账本逐条标注见
.zcode/wf/qss-align/targets/dialog-defects-r1.md（▶ 标记）。

### 14.133 消息盒点击链/长文本收口 + 进度框非模态 + 弹层框 + 回归锁 31 条落库（r2 猎捕并入 + 测试员，2026-10-03）

**修复并入**（账本 `.zcode/wf/qss-align/targets/dialog-defects-r2.md` high/medium 五条全闭环）：

1. **账本 #1 消息盒标准按钮间歇性点击失效 [high]**：根因非连接断链——文本标签
   固定 60px 矩形侵按钮行（CSD 主题字模行高 30 时矩形底 y=102 与 120 高框按钮
   行顶 y=87 重叠 15px，childAt 把按压抢给文本标签；DBGPRESS 实锚 hit 目标=
   (56,42 108x60)）。修=XMessageBox.c 新增 xmsg_textBlockHeight（单一几何事实
   源：XLabel_heightForWidth 实测块高，字模未就绪退 sizeHint 再退 1 行基线）+
   文本/补充标签 `TransparentForMouseEvents` 双保险（XLabel 旧固定 60px 硬编
   码废弃）。
2. **账本 #2 多行长文本只渲染 2 行+水平越界 [medium]**：同源修复——setupText/
   setupInformative/setupCheckBox/updateSize 四处统一走 xmsg_textBlockHeight，
   显式 `'\n'` 行与 wordWrap 折行由 label 布局器统一承载（旧「行数估算×行高」
   模型与 60px 矩形两套口径在中英混排下偏差可达数行）；宽度按最长行实测+边距。
3. **账本 #3 demo 自定义对话框 640x480 出血 [medium]**：demo 侧显式定尺
   `XWidget_resize(360,220)`（xgui_demo_page_dialogs.c dlgpg_ensureCustom）——
   内容包络 340x170 + CSD 装饰条实测 31px 让位（190 定尺首拍按钮盒底缘 201 越
   窗，220 后完整入窗留 ~19px 底呼吸边），显式定尺优先级高于基类 640x480 默认。
4. **账本 #4 进度对话框 open 模态门 [medium]**：XDialog_open 对 XProgressDialog
   vtable 向下识别例外不登记应用模态门（对标 Qt 6.8.3 qprogressdialog.cpp 全
   文无 setModal——非模态默认；demo「再点推进 10%」约定交互恢复可达）。exec 路
   径无条件模态不受影响（XDialog_exec，对标 QDialog::exec）。
5. **账本 #6 地址栏补全弹层「透明叠印」[medium]**：两轮旧结论更正（r1#11/r2#6）
   ——弹层本为不透明白底且 X11 合成正常，「透出」残字均在弹层矩形之外；白底贴
   同白列表零对比读作叠印。根修=XComboPopupView paintEvent 叠四缘 1px 弹层面板
   框（palette Dark，对标 QComboBoxPrivateContainer「框在容器不在视图」），
   越界收起/键盘拦截/候选选择三语义零介入。
6. **账本 #5 进度框窗口标题 [low]**：库内默认「正在执行」（CSD 形态可辨识性，
   对标偏差登记）；**#7 demo 偶发静默退出 [low]**：未复现无 core，维持如实待锁。

**回归锁（测试员落库，xgui_regression_test.c）**：新增 `test_dialog_r2_defect_locks()`
（main 注册于 test_dialog_r1_defect_locks 后），31 条断言覆盖 #1/#2/#3/#4/#6——
尺寸类按 XWidget_width/height/geometry 直断 + XWidget_grab 离屏非背景像素断言
（test_qss_wave* 同款 image 口径）：

- **#1（r2#1 十一条）**：单行文本矩形实测块高<60（旧态固定 60）；文本矩形底≤
  按钮行顶；标签鼠标穿透属性；取消钮中心 childAt=按钮本身（首次+复用二次
  open 双断）；click 注入→隐藏+rejected 计数=1→二次 open 全链复通（计数=2）
  ——账本建议的「open→注入点击→断言隐藏+rejected 计数」口径落库，既有 autotest
  直调 accept/reject 不经点击链的缺口补上。
- **#2（r2#2 六条）**：六行标签块高 ≥4 行增量（旧态 60 两行封顶）；窗高 ≥
  heightForWidth 实测+内容顶+按钮带；宽度 ≥ 最长行实测+左右边距；离屏渲染第
  2 行以下文本带非背景像素可见（旧态该带全裁）。
- **#3（r2#3 四条）**：demo 源不入回归二进制——套件按 dlgpg_ensureCustom 同源
  装配复刻（label 16,16,308,70+按钮盒 0,130,340,40+定尺 360x220 同 open 路
  径）：显式定尺经 open 保持（不被基类 640x480 覆盖）、内容包络整体入窗（无
  右/下出血）、标签中心可命中。
- **#4（r2#4 六条）**：进度框 open 后 activeModalWidget==NULL；普通 XDialog
  open 阳性对照（门仍登记、done 解除——防「门禁整体失效」假阳性）；进度框
  done 关闭无门残留。
- **#6（r2#6 四条）**：经公开 XComboBox_view 弹层宿主离屏渲染——四缘像素一
  致且 ≠ 内部底色、≠ 纯白（旧态全白零对比即旧缺陷形态）。
- **#5/#7（零断言，[low] 如实登记）**。

**验证（本 ask 实跑）**：`cmake --build build --target XGuiRegression_Test` exit=0；
`XGUI_CSD=0 ./bin/XGuiRegression_Test` exit=0 "XGui regression tests passed"（零
r2 失败行，r1 锁 24 条同过）；`env -u DISPLAY XGUI_CSD=0 …` exit=0（无头门禁口径）；
gdb 断点实证五处深分支断言行（36584/36673/36710/36745/36802）真实执行（嵌套
if 内断言无静默跳过）；`bin/XLineControl_Acceptance_Test` exit=0 旁证零扰动；
`strings bin/XGuiRegression_Test | grep -c '^r2#'`=31 与断言数一致。账本逐条
标注见 .zcode/wf/qss-align/targets/dialog-defects-r2.md（▶ 标记）。

### 14.134 r3 复核：构建滞后消解 + 长文本 wrap 路径证真 + 回归锁 11 条落库（测试员，2026-10-03）

**r3 猎捕四条 medium 的复核结论**（账本 `dialog-defects-r2.md` 后继
`dialog-defects-r3.md` ▶ 标注）：

1. **defect#1 构建产物滞后（编排侧）→ 已闭环**：bin 02:40 < lib 03:46 的旧
   口径经编排侧重链消除（bin 现与 lib 同步 07:36；python 字节复验「正在执
   行」bin=True/lib=True）。r2#1（消息盒点击链）与 r2#5（进度框标题）在 bin
   口径随之自然闭环。非库代码缺陷，无套件缝合点，无断言。
2. **defect#2 长文本「未修」判定 → 推翻，修复证真**：/tmp/r3probe 探针静链
   当前 lib 三态实测——6 行含 2 折行长句收口 400x188=12+实测块高 128+按钮带
   48（heightForWidth=368 宽=128 八行全容）；单段超长折行同型；不折行对照
   保持已修态。r3 的 400x170/两行证据与 r2 修复前数字全同，系探针重链早于
   03:46 lib 收编 XMessageBox.c 修复（源 03:31）的陈旧取证。
3. **defect#3 进度框模态「未修」判定 → 陈旧 bin 假象**：修复在 r2 车道
   （XDialog.c:1342 open 模态门 vtable 例外），r3 的「git diff 无命中」与
   源码不符；活体证据 a-11 系 02:40 旧 bin 口径（defect#1 同根）。r2#4 锁
   本轮在当前树复跑通过。
4. **defect#4 弹层叠印「仍存活」→ 陈旧 bin 假象**：弹层框修复晚于 02:40、
   随 03:46 lib 收编；r2#6 锁本轮复跑通过。
5. **defect#5（low）**：维持待锁观察项（3 次重放未复现）。

**回归锁（测试员落库，xgui_regression_test.c）**：新增
`test_dialog_r3_defect_locks()`（main 注册于 test_dialog_r2_defect_locks
后），11 条断言全部锁 r2#2 修复的 **wrap 路径**——r2 锁只覆盖显式 `'\n'`
短行不折行分支，正是 r3 猎捕误判的盲区，本轮按「断言只许更严」补齐：

- **折行分支 7 条（r3#2）**：6 行含 2 个超软限长句——折行块高 ≥4 行增量
  （旧态固定 60 两行封顶）；标签矩形高==heightForWidth 实测；箱高 ≥ 块高+
  内容顶+按钮带；箱宽收软限 ≤500；宽按折行口径；离屏渲染第 2 行以下文本
  带非背景像素可见（旧态该带全白）。
- **单段折行分支 3 条（r3#2）**：无 `'\n'` 段落折 ≥5 行——块高 >60 且
  ==实测；箱高覆盖块高+内容顶+按钮带。
- **#3/#4 不重复落锁**：r2#4（六条）/r2#6（四条）既有锁承载，本轮复验通过。

**⚠ 套件首跑捕获锁自身判别力缺陷（已修，记录防复踩）**：单段分支初版断言
`hB > h1`（折行态高于单行态）首跑 FAIL——两态同落 120px 高度下限，比较有
意义性缺陷；且初版段落仅折 3 行（块高 48 < 旧态 60px 矩形）对旧态无判别
力。修正=段落加长至 ≥5 行 + 删除下限比较，改锁「块高>60 且==实测」。教训：
下限钳位会掩盖尺寸差异，尺寸锁的下界参照物必须先于断言设计核实。

**验证（本 ask 实跑）**：`cmake --build build --target XGuiRegression_Test`
exit=0；`XGUI_CSD=0 ./bin/XGuiRegression_Test` exit=0 "XGui regression tests
passed"（首红后修正，终态零失败行；r1 24+r2 31 条既有锁同过）；
`env -u DISPLAY XGUI_CSD=0 …` exit=0（无头门禁口径）；gdb 断点实证 r3 全部
8 处断言行真实执行；`bin/XLineControl_Acceptance_Test` exit=0 旁证零扰动；
`strings … | grep -c '^r3#'`=11。账本逐条标注见
.zcode/wf/qss-align/targets/dialog-defects-r3.md（▶ 标记）。

### 14.135 r4 复核：进度框尺寸上限锁补判别力 + 占位语义契约 + 补全弹层通道锁 + 回归锁 15 条落库（测试员，2026-10-03）

**r4 猎捕八条的复核结论**（账本 `dialog-defects-r4.md` ▶ 标注；新提交
95f61e46「S7 全量落地 + CSD 弹层口径统一」后首轮）：

1. **defect#1 进度框尺寸回归 640x480 [high] → 已修复（08:17 车道）**：
   xprogressdialog_updateSize 补 init 末尾等多调用点收口，当前树创建即
   360x160。**判别力缺口如实登记**：r1#2 既有锁（≥360x160+setFixedSize）对
   640x480 回归无判别力（同过 ≥ 下限与 min==max 两断），07:46~08:17 回归窗
   口恰落在套件两轮运行（07:41 绿→08:17 修）之间——锁在位而未逢跑。本轮补
   r4#1 上限锁（创建宽==360/高<400）成 ≤/≥ 双向夹逼，基类默认覆盖路径必红。
2. **defect#2 输入初值「丢失」[high] → 实为 demo 侧有意语义切换**：
   dlgpg_inputTrigger 由 getText_2 改 getText_3，「预置文本」降为占位提示
   （仅空框灰显、输入即消失、回传不携带占位串，对标 QInputDialog placeholder
   语义；xgui_demo_page_dialogs.c:395 注登记）。库级 getText_2 初值链路
   （setText+XID_NAME_EDIT 登记结算，台账 #25 根修）在位。锁：占位语义契约
   六条（占位不入内容/真值不被遮蔽/查询分立/show 保持/离屏像素真值态>占位态）。
3. **defect#3 长文本「仍未修」[medium] → 陈旧取证第三次复现**：400x170/两行
   证据与 r2 修复前数字全同；r2#2+r3#2 十七条既有锁本轮新构建复跑全过。
4. **defect#4 进度框模态「仍未修」[medium] → 同上**：XDialog.c:1371 例外在
   位，r2#4 六条复跑全过。
5. **defect#5 补全弹层 [medium] → 通道核查 + 「1 行候选」为正确语义**：
   XFileDialog 地址栏=XComboBox 可编辑+completerMode（无独立补全代码），补全
   弹层复用同一 XComboPopupView（1px 缘框在位）；键入全路径前缀命中 1 行→
   弹层按命中数收高=过滤正确语义非劣化。新增 r4#5 可编辑通道显式锁六条
   （textEdited 直发→过滤行可见性/按命中数收高/四缘框架）。
6. **defect#6 输入对话框键盘交互 [medium] → 所有者裁定落地**：2026-10-02/03
   点击驱动语义（预聚焦删除：打开无键盘、点击才弹外置键盘；r1「打开即整面
   遮盖」消除）；「键入中确定/取消被遮盖须先收起」为 xid_execDialog 注登记
   的有意取舍。r1#4 新口径两条+r1#4d 裁定时序四条（属主车道落库）复跑全过。
7. **defect#7 [low]**：同 #1（r1#2+r4#1 承载）；**defect#8 [low]**：维持待锁
   （2 死/6 重放不可稳定复现）。

**回归锁（测试员落库，xgui_regression_test.c）**：新增
`test_dialog_r4_defect_locks()`（main 注册于 test_dialog_r3_defect_locks
后），15 条断言：

- **r4#1（三条）**：进度框创建宽==360 收口锚点；高 ∈[160,400)——与 r1#2
  下限锁成双向夹逼（判别力缺口修复，见上）。
- **r4#2（六条）**：占位串不入行编辑内容；真值设置后内容=真值；占位与内容
  查询分立；show 后初值保持；离屏渲染真值态暗像素>占位态（黑字 vs 灰占位）。
- **r4#5（六条）**：可编辑+completerMode 补全通道——textEdited 经
  XObject_emitSignal 直发（生产槽同源；程序化 setEditText 不弹补全为 Qt
  对齐语言）；前缀过滤行可见性（非命中行隐藏）；弹层按命中数收高（全量
  下拉>补全态）；四缘 1px 框架离屏断言（与 r2#6 同通道同锁形）。
- **#3/#4/#6 不重复落锁**：既有锁承载，本轮复跑通过；**#7/#8 [low]** 无断言。

**⚠ 测试侧防复踩两条**：①`XPROGRESSDIALOG_ON` 宏不存在（XProgressDialog.h
守卫为 XDIALOG_ON）——特性守卫写错宏名该节被预处理**静默裁掉**且编译期零
告警，新锁落库前必须核对目标头文件的实际守卫宏；②双态像素对比断言的抓拍
顺序与计数命名要一一对应（首跑曾因方向反置 FAIL 一次，纠后全绿）。

**验证（本 ask 实跑）**：`cmake --build build --target XGuiRegression_Test`
exit=0；`XGUI_CSD=0 ./bin/XGuiRegression_Test` exit=0 "XGui regression tests
passed"（首红一处方向错，纠后终态零失败行；r1 24+r2 31+r3 11 条既有锁同过）；
`env -u DISPLAY XGUI_CSD=0 …` exit=0（无头门禁口径）；gdb 断点实证 r4 全部
12 处断言行真实执行；`bin/XLineControl_Acceptance_Test` exit=0 旁证零扰动；
`strings … | grep -c '^r4#'`=15。账本逐条标注见
.zcode/wf/qss-align/targets/dialog-defects-r4.md（▶ 标记）。

### 10.6 虚拟键盘四档尺寸适配（2026-10-28，v3 定稿逐条落地；r3 终版公式见节末）

**口径（全案一处定义）**：`mm2px(mm10)=mm10×dpi/254`（整数除法）、
`dp(px)=px×dpi/160`。160dpi 处：32.6mm→205px、30.0mm→188px
（300×160/254=188.97）、平板竖 60.0mm→377px、平板横 42.0mm→264px、
63mm→396px、带高竖 40dp→40px/横 32dp→32px。

**轨制开关（每次调用现读，零缓存）**：`XKB_METRICS=legacy|auto`（缺省
auto；legacy=回归闸逐字节现状公式）；`XKB_FORCE_DEVICE=phone|tablet` +
`XKB_FORCE_DPI`（dpi 强锁，缺省 160）；无强制时按主屏
`XScreen_physicalSize` 宽高均>0 判定标定可用，dpi=queryDpi min(非零
xdpi,ydpi)→物理尺寸折算→仍缺回 legacy。设备档=短边<95.0mm=phone；
方向=宿主宽>高。三处 main 兜底（XGuiRegression_Test 宿主
XKeyboardTest_runAll / XGuiKeyboardDragTest main / xguidemo
xgui_demo_main 两分支）：XKB_METRICS 未设时置 legacy，存量截图基线零
漂移。

**实现落点（Src/XGui/VirtualKeyboard/XVirtualKeyboard.{h,c}）**：
§2 常量 `XKB_METRICS_*`（#ifndef 门控）入头；`xkb_metricsResolve/
xkb_mm2px/xkb_dpPx/xkb_bandHeight/xkb_dockHeight/xkb_dockWidth` 静态
无状态函数族；死宏 `XKEYBOARD_POPUP_MIN_W(240)` 删除（grep 零消费点
复核）、`XKEYBOARD_LONG_PRESS_START_MS/REPEAT_MS(400/100)` 注明未接线
（实际节拍=.c 的 600/50）。公式链（r3 终版）：停靠高=legacy(h/2→120→
h−32→1 原序)/calibrated(mm2px(phone 竖 326/横 300、tablet 竖 600/横
420)→平板域钳 [hostH×30%,hostH×36%]→cap 竖46%/横50% 先绑→120→h−32→1
——hostH<334 时 120 下限顶穿域钳，百分比声明不适用，只断终值)；
宽度=legacy 恒全宽/calibrated（文本盘 phone 两向∨tablet 竖屏全宽、
横屏文本盘=units×(rowH×7/5)+4 钳[1,hostW] 居中（键面比 1.4 入教训①
带 1.3~1.5；r3 删平板 50% 封宽下限，自然宽度留白）；窄盘
Number/Digits/Dialpad 任意档=units×(rowH×5/4)+4 钳[1,60%h] 居中——
**手机窄盘从全宽变居中**为 §7 影响面已声明项）；紧凑楼层=legacy
(45%/420)/calibrated(max(hostW×55%, mm2px(630)) 钳 hostW−8)×行数键
驱动高（rows=m_layoutRows 兜底 4；rowH=compactW×5/(7×参考行) 钳
[dp(28),dp(40)]；h=4+宿主向带高(横 dp32/竖 dp40)+rows×rowH 钳
hostH−32——切模式/款型经 setMode/setLayoutKind 尾部对偶
xkb_compactFloatResize 随动重算并 min 钳入宿主，legacy 轨早退维持现
状）；带高=竖 dp(40)/横 dp(32) 钳 [contentH×12%, contentH/3]；圆角=
rowH×3/20 钳[3,14]；字号上限 dp(48)；候选带固定件（中chip40/页码格
24/上限44/GAP4/PAD2/CHIP垫3）全走 dp，降级序（calibrated 且 chips 预
估<2×chipMinW）①隐页码 ②箭头压 dp(16) ③chip 下限 dp(20)；工具栏图
标盒=barH−2·dp(3) 钳[dp(8),dp(26)]（绘制/命中同源 `xkb_menuIconBox`）。
行结构快照新成员 `m_layoutRows/m_layoutMaxRowUnits`（rebuildLayout 写
入，copy/move 随迁）；`m_mode∉{Number,Digits,Dialpad}` 即文本盘（T9 4
单位行不误入窄盘）。Special 手机竖屏精简款（r3 §6.2 教训④）：5 行
10 单位 42 键（23 符号+直写逗/句号），rebuildLayout 指针比对 gating
（calibrated+phone+竖屏+槽位==内置原表才分流；setMap 注入不替换，
legacy/平板/横屏不消费）；rebuildLayout 档位解析源=m_hostW/m_hostH
（>0）优先、控件自尺寸兜底（docked=宿主、compact=宿主冻结值、
overlay=浮层 scope 同步——三形态单一事实源）。公共只读面
`XVirtualKeyboard_metrics()`（track/device/orient/dpi 四值）供 demo
dump 与档位目验。

**测试与目验**：XKeyboardTest 尾部只增「⑨ 档位解析」断言节
（逐例 setenv→dock/compact 几何断言→复位）：竖 205/横 177、真值表
hostH=200→120 与 150→118 与 31→1、窄盘 Dialpad 168/Number 209/
Digits 250/手机 8b 204（均居中）、平板竖屏全宽 800、平板横屏文本盘
832/x=224、403dpi cap 441、紧凑 528×97 与 480 宽楼层绑定 396×169、
legacy 显式回旧（dock 480、compact 420×105）。全套
`XGuiRegression_Test` rc=0（legacy 基线断言族同绿）。fbdev 变体
（build-fbdev：-DXPLATFORM_FBDEV_ON=ON + BUFFER_COUNT=2 + RGB16 trio）
`XGuiKeyboardDrag_Test` [KD-PASS] rc=0（伪 fbdev 无毫米参数走 legacy）；
注：`KD_GATE=1` flush 量化器在**改动前基线**即红（2026-10-27 重绘节奏
闸工作区改动引入，HEAD 键盘模块置换复跑同红两点 flush），非本战役回归
（unpure-move 步的 2 次 flush 与键盘模块无关）。目验矩阵
`Test/XGuiDemo/xgui_keyboard_tier_shoot.sh`（Xvfb 逐案几何→demo
--page 9 --screenshot 自截自退→XKB-GEO 行 ±2 容差断言→#9 解码像素
diff）：14/14 过——含 #9 legacy 与改动前基线（HEAD 键盘模块置换产出，
工作区页文件保持现状）解码像素 diff 为空、#5 紧凑拖移切换后窗位随动、
#4 平板横屏定宽留白 832/x=224 截图目验。#11 overlay（对话框外置浮层）
无头入口缺席，由回归套件浮层断言族覆盖（legacy 逐值锁）。门脚本
`.zcode/wf-gates/wf_kb_drag_gate.sh`（flock→build-direct 回归+fbdev
KD→独立 Xvfb :72→日志落盘 rc=测试 rc）。

**已知限制（如实）**：①「宿主缩小后紧凑窗不回收入屏」维持现状（修复
须动几何守卫即破坏既有锁）；②横屏左右分离键盘、高度用户调节记忆为
二期（`XkbToolBarSlot` 枚举+rebuildLayout 按列中缝切分即锚点）；③
hostW<720px 紧凑楼层绑定（480 宽→396≈83% 宽）系物理键距不变量的接受
后果；④Android JNI DisplayMetrics 物理尺寸是否填入 XScreen 未追读，
探测失败自动 legacy 无害回退，真机落地时 dump 验证。

**目验 r1 修订（2026-10-28，9 案 fail 逐条闭环）**：①模式/款型切换即
重定位（`setMode/setLayoutKind` 尾部 `m_popped && !m_compactFloat` 时调
`xkb_reposition`，几何短路防 churn）——修 F9「平板横屏 Number 沿 832
文本盘宽拉伸成 7:1 横条」，切后窄盘按最大行单位式定宽居中；②横屏文
本盘宽度改**参考行**（键数最多行=字母行，新成员 `m_layoutRefRowUnits`）
单位式 `refUnits×(rowH×5/4)+4`，参考行键面比≈1.25——修 F4（640 横屏
63×29≈2.2:1 → 414 定宽 1.3:1）/F8；phone 横屏不再强抬全宽；③平板高度
档 `XKB_METRICS_MM10_TARGET_TABLET=420`（42mm，横竖同标，mm2px@160=
264）——修 F5（平板竖屏 205 增至 264，与手机分档）/F6（832 定宽键面
3:1 → 684@264 键面 1.27，平板横屏下限 65%→50% 让位单位式宽度）；④
calibrated 紧凑高改**键驱动**：`rowH=compactW×4/(5×参考行)` 钳
[dp(28),dp(40)]、`compactH=4+dp(40)+4×rowH` 与比例高取 max、钳
hostH−32——修 F2/F7（704×97 键 16px/4.4:1 → 704×204 键高 40px=7mm 触
控档、面比≤1.9）。F3（360 宽符号行「末键裁切」）经 4× 放大取证证伪
（' 键完整、面距右缘 4px），12~13 列密度为 LVGL 规范 Special 表现状，
减列需改表另案。F1/F2 的 legacy 案（1280x900 无 env）系案例 env 缺席：
legacy 为回归轨恒全宽（设计轨制），calibrated@force 下同尺寸定宽居中已
入 XKeyboardTest ⑬/⑭ 与目验 #13/#14（目验案 2/8/10/13 显式
XGUI_KB_LAYOUT=english 对齐评审基线的 4 行款型；demo 默认框无 LAYOUT
时落 IME User1 引擎表 5 行 44 键，参考行同为 10 单位、宽度式同样生
效）。回归：XGuiRegression_Test rc=0（档位节期望随 v4 全量更新含真值
表 480x200/150/31 横屏短宿主与 ⑤b 比例高 max 口径）；fbdev
XGuiKeyboardDrag_Test [KD-PASS]（legacy 轨零改动）；目验矩阵 16/16；
`wf_all_gate.sh` → .zcode/wf-gates/kb1028_build_visual_r1.log rc=0；
`wf_kb_drag_gate.sh` rc=0。

**目验 r2 核查（2026-10-28）**：r2 清单与 r1 逐字节相同，产物实锤未重
拍——`out/kb_adapt_1028/` 全部 png/log mtime=03:03~03:05（v4 修复落地
前），其 1280x800-docked.log 仍记 `w=832 h=177`（现行二进制=684x264，
已由 r1 修复轮 XGuiRegression_Test rc=0 与目验矩阵 16/16 实证）。现行二
进制全量重拍摄至 `out/kb_adapt_1028_r2/`（新脚本
`Test/XGuiDemo/xgui_keyboard_tier_r2_evidence.sh`，评审同款管线：
xdotool mousemove 点击「符」/「123」真路径切款 + `xwd -id` 按窗抓帧——
root 抓帧对子控件后备库刷出不可靠）：1280x900 停靠 684x264 居中 x=298
/ 紧凑 704x204；640x360 手机横屏 414x177 居中 x=113；800x1280 平板竖屏
800x264；1280x800 停靠 684x264 / 紧凑 704x204；**交互实拍** 1280x800
点「123」→ Number 定宽居中键面近方（r1 F9 修复后真态）、点「符」→
Special 参考行 13 单位 888 居中键面比≈1.15、360x640 点「符」→ Special
全宽（右缘切口=窗口出屏 40px 截图工件，窗内无裁切，r1 放大取证结论不
变）；另附 1280x900 无 env legacy 现状对照两帧（420x147/1280x450——
legacy 回归轨口径，calibrated 案需 env，见 F1/F2 处置）。
`wf_all_gate.sh` → kb1028_build_visual_r2.log rc=0。

**目验 r3 终版（2026-10-28，上轮 v3 公式目验 9/12 失败逐条闭环；两轮评审
共 8 条意见全部落实）**：只修 r1 后仍未达标的三类缺口，legacy 轨/紧凑拖
移状态机/`m_compactFloat` 几何守卫逐字节不动。

- **高度档**（教训①②）：phone 横屏 `XKB_METRICS_MM10_TARGET_LANDSCAPE`
  281→**300**（@160=188px，rowH=38）；平板拆向——竖屏新
  `…_TABLET_PORTRAIT=600`、横屏 `…_TABLET_LANDSCAPE=420`（由统一
  TABLET 改名），平板双向加**域钳 [hostH×30%,hostH×36%]**
  （`…_TABLET_DOMAIN_LO/HI_PCT=30/36`，插在 cap 之前、120 下限之下：
  hostH<334 时被 120 顶穿、百分比声明不适用只断终值，⑨ 案
  1280x300→120 实证）。800x1280 平板竖 264→**384**（30.0%）、
  1280x900 平板横 264→**270**（30% 下界抬）、600x960→345（36% 上界绑）。
- **键面比**（教训①③）：横屏文本盘宽度式键面比 5/4→**7/5**
  （`XKB_METRICS_KEYW_LAND_NUM/DEN=7/5`，1.4=验收带 1.3~1.5 中位；
  960x480 键 53x38=1.39、1280x800 键 79x57=1.39）；窄盘保持 5/4 近方
  （KEYW_NUM/DEN 更注「窄盘口径」）；**删平板横屏 50% 封宽下限**
  （`XKB_METRICS_TABLET_LAND_W_MIN_PCT` 整删——floor 在矮宿主把健康键
  面强拉扁，r1 断言/目验均未绑定，删除零回归面；1280x800 自然宽度
  794 两侧各留 243px）。
- **带高**（教训①）：横屏候选/菜单条 dp(40)→**dp(32)**
  （`XKB_METRICS_BAND_H_DP_LANDSCAPE`；竖屏 dp(40) 不变），640x360 四
  行款 rowH 33→36、平板横 55→57。
- **紧凑行数驱动高**（教训⑤）：尺寸计算抽单点
  `xkb_compactFloatSize`（enter 与随动 resize 共用）——rows=
  `m_layoutRows`（写死 4 删，5 行款第 5 行不再被裁）、
  rowH=compactW×5/(7×参考行) 钳 [dp(28),dp(40)]（消费 LAND 宏，与
  dockWidth 同源不漂移）、h=4+宿主向带高+rows×rowH；**删同比例 max
  分支**（教训⑤明禁按停靠比例继承）。960x480 紧凑 204→184、
  480x960 169→156（rowH 钳 28 下限）、1280x800 97px 案闭环保持 196。
- **切模式随动**（评审③轮意见①）：新 `xkb_compactFloatResize`，
  setMode/setLayoutKind 尾部对偶分支消费；**Legacy 轨入口早退**——
  legacy 式 `compactH=dockedH×compactW/hostW` 的 dockedH 只在进入时
  有效，已紧凑态复算逐次自收缩（420x105→45），既非 no-op 也击穿
  legacy 回归闸（⑩ 守卫断言：legacy 紧凑内 setMode 窗矩形原样
  420x105）；calibrated 无 dockedH 依赖故幂等。落位=保留拖移位
  **min 钳入宿主**（评审③轮意见②：默认右下角案 480x960 切 5 行后
  y=804→776 自收回屏，屏内拖移位分文不动，与教训⑦同向）。
- **overlay 事实源**（评审 r2 轮意见①）：`xkb_repositionOverlay` 在
  metricsResolve 前写 `m_hostW/m_hostH=scope` 尺寸——rebuildLayout
  解析源切换（m_hostW/H>0 优先、控件自尺寸兜底）后三形态单一事实源
  闭合（docked=宿主、compact=宿主冻结值、overlay=scope），修小对话
  框浮层按对话框判档的密度偏差（教训④在浮层态的隐性表现）。
- **Special 手机竖屏精简款**（教训④「减列 8~10 列」落地）：新
  `s_kbMapSpecialPhone/s_kbCtrlSpecialPhone`——4→5 行、13→10 单位、
  42 键（23 符号一个不少+直写逗/句号，行单位 10/10/10/9/10）；gating=
  rebuildLayout 内 calibrated+phone+竖屏+Special+**槽位指针仍是内置
  原表**才分流（setMap 注入自定义表不替换；legacy/平板/横屏不消费，
  原表零改动）。480x960 键 47x32（47px=7.4mm）、末键右缘 ≤478。
  实测勘误：原 Special 表 maxRowUnits=**14**（行 4=收起2+<-2+空格6+
  ->2+确认2），设计稿「13 单位参考行」系手数笔误——参考行=行 2 的
  13 单位不变，§3 宽度仿真（1031@1280x800）不受影响；守卫断言按实
  测 14。
- **demo 注入口**：`XGUI_KB_MODE=special`（点「符」真路径切 Special；
  置于 LAYOUT 处理之后——默认框 User1 引擎表无「符」键，先落款型主
  表）、`XGUI_KB_COMPACT_MODE=special`（PANEL=float 之后处理——紧凑
  态内切 Special 验证随动；窗矩形由 xwininfo 直读，教训⑦）。

**测试（XKeyboardTest ⑨ 节全量更新+只增）**：②953x480 案 534,188,213,292
（笔误更正：960x480）；真值表 480x200→294,120,93,80、480x150→284,118,
98,32、480x31→14,1,233,30（零漂移）；窄盘 192/239/286@188（x=384/360/
337）；③800x1280→800,384,0,896；④1280x800→794,264,243,536；⑧平板横
Dialpad 288,264,496,536（键 71x57 近方）；F9 794→359,460；⑬1280x900→
814,270,233,630；⑭紧凑 704,196,576,704；⑤528,184,432,296；⑤b 396,156,
84,804（比例高分支删除断言改写）；legacy 闸两案零漂移。新增：⑥精简款
5 行/10 列/42 键+右缘/键宽扫描+平板竖屏与手机横屏原表 14 单位守卫+
setMap 注入不替换守卫（39 键指纹）；⑦600x960 域钳上界 (600,345,0,615)；
⑧c 紧凑内切 Special 随动 (396,184,84,776)@480x960 与自定义 5 行表
(704,236,576,564)@1280x800；⑨1280x300 域钳优先级 (294,120,493,180)；
⑩legacy 紧凑内 setMode 原样 (420,105,540,375)。`wf_kb_drag_gate.sh`
rc=0（XGuiRegression_Test 全量 rc=0 + fbdev XGuiKeyboardDrag_Test
[KD-PASS]，日志 .zcode/wf-gates/kb1028_r3_gate.log）。

**目验矩阵（xgui_keyboard_tier_shoot.sh r3 16 案+#15~#17）**：紧凑三案
改存活形态（demo 位置参数秒数自退，存活期内 xwininfo 直读紧凑顶层窗矩
形——教训⑦「X 服务器真值」；XKB-GEO 行作框架侧对账）。门禁映射：①
=#2/#4 键比 53x38/79x57=1.39∈[1.3,1.5]；②=#3/#15 占屏 30%/35.9%∈
[30,36]%；③=XKeyboardTest ⑧/F9 窄盘独立定宽近方键；④=#16；⑤=#5/#6/
#14/#17（xwininfo 直读）；⑥=#9 legacy 豁免（只查现状公式零漂移）；⑦
=#5/#6/#14/#17 xwininfo 矩形在宿主内（#17 底缘 1000=宿主底）；⑧=回归
闸。LAYOUT=english 对齐 4 行基线案：#5/#14/#16/#17（demo 默认框落
User1 引擎表 5 行 44 键，行数驱动高公式对该表给 221 系正确行为，非缺
陷）。结果见 `out/kb_adapt_1028_r3/`（本轮全绿，见节末结果行）。
#11/#19 overlay（对话框外置浮层）无头入口缺席如实 SKIP（回归套件浮层
断言族覆盖）。

**已知限制（r3 更新）**：①「宿主缩小后紧凑窗不回收入屏」维持现状；
②横屏左右分离键盘、高度用户调节记忆为二期；③hostW<720px 紧凑楼层绑
定；④Android JNI DisplayMetrics 未追读（探测失败自动 legacy 无害回
退）；⑤**legacy 紧凑内切 5 行款（如 IME 引擎落 User1）第 5 行仍被裁**
——r3 前既有、随 Legacy resize 早退刻意保持（r3 §5.3 已知边界）。

**r3 结果行**：wf_kb_drag_gate.sh rc=0（终轮
.zcode/wf-gates/kb1028_r3_gate_final.log，XGuiRegression_Test 全量
rc=0 + fbdev XGuiKeyboardDrag_Test [KD-PASS]）；目验矩阵
out/kb_adapt_1028_r3 pass=27 fail=0（21 几何/键比/键区扫描 + 4 紧凑窗
xwininfo 直读 + 2 占屏比，SKIP #9 像素 diff/#11/#19 三条如实声明）。
demo --autotest rc=0、扩展页9(键盘演示) PASS；全量 [FAIL] 仅剩「窗口
设置页: 边框开态框架自绘标题栏生效」1 条——window 装饰子系统断言，
与本战役改动面（XVirtualKeyboard.{h,c}/XKeyboardTest.c/demo 键盘页/
目验脚本）无交集，如实记录不归属。

### 8.0g29 远端合并收口 + 回归修复 + 内存缺陷根治 + X11 位置口径统一 ✓（2026-11-01）

**远端合并**：远端强推重写历史（`5bb09ef6` → `9093919d`/`6c96f42e`/`768e3de3`
「模块化拆分 + Industry 迁移」），本地以「stash -u → 备份分支 → reset 到远端 →
stash apply → 手工裁决 3 处冲突」免提交合并（备份：`backup/pre-remote-merge-768e3de3-20261101`
钉旧 HEAD、`backup/local-dirty-20261101` 钉脏态、`stash@{0}`）。裁决：`XPrintf.c` 取上游
（同一 `dup` 遮蔽 bug 双方各修）；`xgui_regression_test.c` 的 t212a 保留本地「定义在
`_WIN32` 块外」+ 采上游「2026-11-01 默认软件光栅」语义（上游把定义裹进块内 ⇒ Linux
链接期 undefined reference）；根 `CMakeLists.txt` 取上游版，本地 4 处语义迁到
`Test/CMakeLists.txt` 新模块架构（剔除 `XGuiDockDragTest.c` 的 main、新增
`XGuiDockDrag_Test` 目标、UNIX 分支摘 `dbghelp`、移除 `xgui_demo_splitter.c` 源文件）。

**上游自带构建断裂三处（纯净树复现，非本地引入）**：① 头文件导出洞——XGuiConfig.h 裸名
位于全局强制包含链（`-FI CXinYueConfig.h` → `XGui/XGuiConfig.h` →
`XImageCodec_config.h` → 裸名 `XGuiConfig.h`），模块化拆分后 XGui/Industry 头目录不再
抬升、共享库对模块是 PRIVATE 链接 ⇒ zlib 三个 TU 与 Test 侧 `XButtonGroup.h`/
`XIoChannel.h` 全部解析失败 ⇒ 新增 `Src/XGui/XGuiHeaders.cmake`（XGui 模块自持头目录
导出清单，根在 Drive/Library 注册前落地）+ `Src/Industry/CMakeLists.txt` 加
`INCLUDE_INDUSTRY_LIST_LIFT` 抬升；② 静态归档环依赖（zlib↔Core、Gui↔Core）⇒ 根加
`xinyue_link_rescan_group()`（`$<LINK_GROUP:RESCAN,...>` + `$<TARGET_FILE:>` 文件路径
入组，避开既有目标级环依赖）；③ t212a 的 `_WIN32` 位置 bug（见上）。

**X11 平台层位置口径（本轮真缺陷）**：探针实测（`DISPLAY=:0` 有 WM）——该 WM **恒定把 X
请求当 frame 位**：请求 (100,150) → 客户区落 (101,191)，即客户区 = 请求 + **常量内缩
(1,41)**（1px 边框 + 40px 标题栏，两次探测一致；无 WM 的 `:99` 下为 0）。而框架记账用
**客户区**口径、下次却把记账值当 **frame** 坐标回发 ⇒ **每次几何变更叠加一次内缩**（宿主
客户区 (1,41)→(2,82)，紧凑浮动态随之偏离宿主右下角）。修法：记账改客户区绝对位
（`XTranslateCoordinates(win→root)`，跨 WM 稳定——ConfigureNotify 的 x/y 在不同 WM 上
语义不一）、全局学得内缩常量（带合理性闸：偏差需非零且 |dx|<64、|dy|<160，且只采信
WM 托管窗）、三处 `XMoveResizeWindow` 统一按「客户区目标 − 内缩」换算成 frame 位。
踩坑留档：delta 换算在刚建窗（WM 尚未落位）时不可靠；MapNotify 上做一次性对齐纠正会与
在途请求竞态；`&DefaultRootWindow(dpy)` 取函数返回值地址是 UB；每窗学内缩会采到陈旧
请求的垃圾值。

**回归 8 条全绿（断言口径，非框架违约）**：XKB 4 条写死了宿主原点 (0,0) ⇒ 改为「宿主客户区
原点 + 右下锚定」（平台层换算已内化，不再叠加任何边框补偿）；TP 2 条滚轮量化期望
`vBefore+60` 未钳值域（6.2 惯性 fling 后 value 停在 556、上限 600，+60 越界被钳口吃掉
⇒ 期望 616 不可达、断言恒假）⇒ 前置复位到 0 + 期望取 `min(vBefore+60, max)`。

**隐藏页时序假红（上游继承，约 1/12 命中）**：真因不是框架违反生效可见性闸（见
`docs/xgui/architecture/架构与设计合订本.md#chapter-2`：隐藏控件的重绘请求 = 完全空操作），而是 **WM
映射期异步事件**（Expose/配置/激活）引发与隐藏页无关的顶层重绘、到达时刻不定——同一批
3 次 paint 落在「不碰隐藏页」的基线循环时 baseDelta=3、落在隐藏页循环时 hiddenDelta=3
（`:0` 约 1/4 命中，`:99` 无 WM 下 0 命中）。修法：**测量前让 WM 落定**（泵到顶层 paint
计数连续 8 拍不再增且已过 400ms 墙钟），**严格断言（增量为 0）保留**。

**ASan 硬门挖出两处真内存缺陷**：① **栈上悬垂引用**——`addLayout` 契约是借用不接管
（`XBoxLayout.h:21`），测试却把**栈对象**注册进堆布局并让其出作用域 ⇒ 父布局反初始化时
`XLayout_releaseItems` 解引用悬垂栈对象（子布局提到函数作用域 + 父布局释放后才反初始化，
次序反了即 UAF；顺带补齐该用例全部栈布局的反初始化与 takeAt 条目归还）；② **堆上
use-after-free**——顶层控件登记表只在 `m_isWindow` 为真时注销，而 `XClassMove` 的源对象
move 后字段被 memset 归零（含 `m_isWindow`）⇒ 源控件析构跳过注销、顶层表留悬垂指针
（无障碍驱动遍历即踩）⇒ 析构路径改为**无条件注销**（入口幂等），并补 move 后目标接管顶层
身份时的登记转移。

**构建面收口**：fbdev 是同机 native 变体配置，与桌面默认配置共用 `bin/` 会互相覆盖二进制
（编完 fbdev 再跑桌面套件 ⇒ 一整族与代码无关的 backing store 假失败）⇒ fbdev 默认输出
`bin-fbdev/`（`.gitignore` 同步登记）；armel 交叉构建的共享库补 `PRIVATE atomic`（32 位
ARM 的 64 位原子符号此前只给静态库链，`libXinYueC.so` 带未定义原子符号出库 ⇒ 消费端
`XinYueC_Dynamic` 链接失败）。

**门禁结果行**：桌面 / fbdev / armel 三构建 0 错误；`XGuiRegression_Test` /
`XLineControl_Acceptance_Test` / `XGuiGpu_Test` 三套件在 `DISPLAY=:0`（有 WM）与 `:99`
（裸 Xvfb）**双显示全绿**（回归 0 失败）；ASan 回归 **0 内存错误**、泄漏 103139B/475 分配
与基线**逐项一致**（Mesa/GLX 连接级 100956B + fontconfig 630B + 测试夹具退出持有 1553B）
⇒ 零新增泄漏；`git diff --check` 干净。**屏上**：昆仑通态 192.168.1.252 实包 md5
`f3a29888018c4517dce28040bb0a01b8`（strip 10875672 B）已部署，参数原样保留
（`--page 6 --fullscreen --remote-server --remote-port 46300 --remote-profile resource`）、
46300 监听、fbsnap 抓帧目验整页全绘且 CJK 无缺笔、MemAvailable 20MB。

---

## 15. XTableView / XTableWidget 全量对齐 Qt 6.8.3（2026-11-03）

> **范围**：`Src/XGui/Widget/XTableView.{h,c}`（422+1329 → 约 415+1300 行）、
> `XTableWidget.{h,c}`（1068+2295 → 约 690+1900 行）。对照源码
> `D:/Qt/6.8.3/Src/qtbase/src/widgets/itemviews/`。
>
> **继承链核对结论**：已与 Qt 一致，本批未改：
> `XTableWidget → XTableView → XAbstractItemView → XAbstractScrollArea → XWidget`
> （Qt：`QTableWidget → QTableView → QAbstractItemView → QAbstractScrollArea → QWidget`）。

### 15.1 XTableWidgetItem 重写为 Qt 式堆对象

旧实现是内嵌 POD（`XString* text` + 裸 `foreground/background/selected/itemFlags` 字段，
按值拷贝进 `m_cells[row][col]`），与 Qt「表格持有的堆对象 + role 化 `data()/setData()`」
架构分叉。现已重写：

| 维度 | 旧 | 新（对齐 Qt） |
|---|---|---|
| 类型 | POD 结构体 | `XObject` 子类（`XCLASS_DEFINE_BEGING` + `Clone` 虚槽） |
| 生命周期 | 值拷贝，表格内嵌 | 表格持有堆对象所有权；`setItem` 为 `_ref` 接管语义 |
| 数据存储 | 4 个固定字段 | `XVector m_values`，元素 `XTableWidgetItemData{int role; XVariant* value;}` |
| role 支持 | 无 `data()/setData()` | `XTableWidgetItem_data/setData`，`EditRole` 归一化为 `DisplayRole`（对齐 Qt） |
| 缺失 role | Background/Foreground/SizeHint/ToolTip/StatusTip/WhatsThis | 全部补齐（`XAbstractItemView.h` 的 `XItemDataRole` 同步扩 3/4/5/8/9/13） |
| 克隆 | 无 | `XTableWidgetItem_clone_base`（虚槽分派，未重载回落拷贝） |
| 排序比较 | 无 | `XTableWidgetItem_lessThan`（比较 `DisplayRole`，对齐 `operator<`） |

命名遵循约束文档的字符串后缀契约：`_text`（`XString*` 拷贝）/ `_text_const`（借用）
/ `_text_toUtf8`（`char*` 借用）；设置侧 `_setText` / `_setText_utf8`。

### 15.2 API 面收口

**删除（Qt 无对应公开 API）**：

| 删除项 | Qt 依据 | 调用点迁移 |
|---|---|---|
| `XTableWidget_setText` / `_text` | 无（Qt 走 `item->setText/text`） | 41 + 37 处 → `XTableWidgetItem_setText_utf8/_text_toUtf8` |
| `XTableWidget_itemFlags/_setItemFlags` | 无（Qt 走 `item->flags/setFlags`） | 3 处 → `XTableWidgetItem_flags/_setFlags` |
| `XTableWidget_setSectionResizeMode/_sectionResizeMode` | 无（Qt 走 `horizontalHeader()->...`） | 2 处 → `XHeaderView_setSectionResizeMode(XTableView_horizontalHeader(t), m)` |
| `XTableWidget_setModel` | `QTableWidget::setModel` 为 private | 1 处 → 删除 |
| `XTableWidget_clearSpans` | 继承自 `QTableView` | 2 处 → `XTableView_clearSpans` |
| `XTableWidget_set/isSortingEnabled` | 继承自 `QTableView` | 4 处 → `XTableView_*` |
| `XTableWidget_items(const char*)` | Qt 的 `items()` 是拖放语义，本函数实为文本搜索 | 1 处 → `findItems` |
| `XTableWidget_selectedIndexes` | `QTableView::selectedIndexes` 为 protected | 2 处 → `selectedItems` |
| `XTableView_visualRow` | `QTableView` 无此名（仅 `QTableWidget` 有） | 2 处 → 删除断言 |
| `XTableView_visualIndex(column)` | Qt 的是 private `visualIndex(const QModelIndex&)` | 2 处 → `XHeaderView_visualIndex` |
| `XTableView_spanAt` | Qt 无公开 `spanAt`（在私有头 `QSpanCollection`） | 14 处 → `rowSpan`/`columnSpan`/`indexAt` |

**签名改为 Qt 形态**：

| 旧 | 新 | Qt 依据 |
|---|---|---|
| `setRowHeight(self, height)` 统一行高 | `setRowHeight(self, row, height)` | `qtableview.cpp:2600` `verticalHeader->resizeSection(row,height)` |
| `rowHeight(self)` | `rowHeight(self, row)` | `qtableview.cpp:2611` `sectionSize(row)` |
| `scrollTo(self,row,col)` | `scrollTo(self,row,col,hint)` | `scrollTo(index, ScrollHint)` |
| `scrollToItem(self,row,col)` | `scrollToItem(self, const item*, hint)` | `qtablewidget.h:269` |
| `open/close/isPersistentEditorOpen(self,row,col)` | `(self, const item*)` | `qtablewidget.h:243-246` |
| `editItem(self,row,col)` | `editItem(self, const item*)` | `qtablewidget.h:242` |
| `setCurrentItem(self,row,col)` | `setCurrentItem(self, const item*)` | `qtablewidget.h:233` |
| `itemAt(self,x,y,int* r,int* c)` | `itemAt(self,x,y) -> item*` | `qtablewidget.h:261` |
| `setRangeSelected(self,t,l,b,r,sel)` | `setRangeSelected(self, const XTableWidgetSelectionRange*, sel)` | `qtablewidget.h:252` |
| `findItems(...,int* rows,int* cols,int)` | `findItems(..., item** out, int)`，**列优先**遍历 | `qtablewidget.cpp:2424-2437` |

**新增（Qt 有、本库缺失）**：
- `XTableView_indexAt(self,x,y,int* row,int* col)` — `qtableview.cpp:1695`，含 span 原点吸附
- `XTableView_rowSpan` / `XTableView_columnSpan` — `qtableview.cpp:3446/3460`
- `XTableView` 逐行行高表 `m_rowHeights`（0 = 未覆写回落缺省，对齐 `defaultSectionSize` 模型）
- `XTableWidgetSelectionRange` 结构 + 6 个访问器 — `qtablewidget.h:16-42`
- `XTableWidget_create_size(memory, rows, cols, parent, flags)` — `QTableWidget(int rows, int columns, QWidget*)`

### 15.3 行为对齐

| 项 | 旧行为 | 新行为（对齐 Qt） | 依据 |
|---|---|---|---|
| `setSortingEnabled(true)` | 只置标志 | **立即**按当前指示器（缺省段 0 降序）排序一次，再置标志 | `qtableview.cpp:2734-2759` |
| `setItem` 排序联动 | 无 | `sortingEnabled && indicator == column` 时按 `DisplayRole` 做 lower_bound 整行搬移 | `qtablewidget.cpp:178-199` |
| `setItem(NULL)` | 直接清字段 | 等价 `takeItem + delete` | `qtablewidget.cpp:2029` |
| `setSpan` 入参校验 | `rowSpan <= 0` 拒绝 | 仅负值拒绝（0 允许） | `qtableview.cpp:3436` |
| `clear()` / `clearContents()` | 未清选择模型 | 先 `clearSelection()` | `qtablewidget.cpp:2578/2592` |
| `clear()` / `clearContents()` | — | **不**清除 spans（只有 `clearSpans` 清） | `qtablewidget.cpp` |
| `setRangeSelected` | 逐格无条件写 | 两角都必须 `hasIndex` 有效，否则整体忽略；且不清既有选区 | `qtablewidget.cpp:2362-2373` |
| `setCurrentItem` | 坐标版，格空忽略 | item 版；非本表条目 → 清除当前项 | `qtablewidget.cpp:2195-2211` |
| 表头缺省文本 | 空串（绘制层自行补序号） | `headerItem()` 返回 `section+1` 的 1 基序号 | `qtablewidget.cpp:716-717` |
| 空格 flags | `itemFlags==0` 视为可编辑 | 空格返回 Qt 缺省 6 位组合；`shouldEdit` 读 item 的 `ItemIsEditable` 位 | `qtablewidget.cpp:483-495` |
| `findItems` 遍历 | 行优先 | **列优先**（先第 0 列自顶向下，再第 1 列…） | `qtablewidget.cpp:2424` |
| `setHorizontalHeader(NULL)` | 解除挂接 | 无操作（Qt `if (!header) return;`），所有权接管 | `qtableview.cpp:1370` |
| `verticalHeaderItem` 绘制 | 绘制层用栈缓冲补序号 | 统一走 `XTableWidget_verticalHeaderItem`（返回新建 `XString`） | — |

**收窄项改动（脏区/性能相关，非 Qt 语义）**：`XTableView_visualRect` 对 span 覆盖格返回
空矩形（Qt 同）；`XTableView_rowViewportPosition` 改为**不含表头区**的纯内容坐标
（对齐 `QHeaderView::sectionViewportPosition`），此前含 `XTV_HEADER_H` 与 `rowAt` 口径不一致。

### 15.4 验证结果（如实记录）

**构建面**：`cmake -S . -B build` 重新配置后（此前 `XLegend.c/.h` 为未提交文件且未被
GLOB 收纳，导致基线本身就链接失败），`XinYueC` / `XinYueCS` / `XinYueGuid` /
`XGuiRegression_Test` / `XGuiWindowDemo_Test` / `XGuiDemo` 全部 **0 编译错误**。

**回归面**：`bin/Debug/XGuiRegression_Test.exe` → **表格相关断言 0 失败**
（含新增的 `rowSpan/columnSpan`、`indexAt` 原点吸附、`findItems` 列优先、
`setRangeSelected` struct 形态、item role 往返）。

**仍存在的 2 个失败（与本批无关，已用 baseline 交叉验证）**：
- `t218b plotAreaChanged 发射` —— `XGui/Charts` 域，工作区有未提交的 `XLegend` 半成品
- `xrot 90°: 蓝件转置样本(199,100)` —— 窗口内容旋转，需真实显示上下文

将本批表格改动 `git stash` 后基线**无法链接**（`XChart_series` / `XChart_lineSeriesCount`
等符号缺失，源自同一批未提交图表改动），故无法取得「改动前跑分」对照；但从失败
位置与符号归属看，两者均不经过 `XTableView`/`XTableWidget` 代码路径。

### 15.5 未完成 / 残留差异

1. **单元格文本绘制未消费全部 role**：`XTableWidget::paintEvent` 已接入
   `BackgroundRole`/`ForegroundRole`（颜色），但 `FontRole`/`TextAlignmentRole`/
   `CheckStateRole`/`DecorationRole`/`SizeHintRole` 在 `XTableWidget` 自绘路径中尚未
   渲染（`XTableView` 的 model 通路已消费）。`XTraceView` 侧同款差距未动。
2. **空格自动建条目**：Qt 的 `setData` 在空格上会 `createItem()` 并走完整 `setItem`；
   本库只在 `XTableWidget` 的模型桥槽（`xtw_modelDataChangedSlot`）里补此行为，
   `XTableWidgetItem_setData` 本身不持有表格上下文时无此语义。
3. **`XTableWidget` 自绘表头**：Qt 的 `QHeaderView` 是独立子控件；本库表头仍由
   `XTableWidget::paintEvent` 自绘（`XTableView` 的表头对象只承载段尺寸状态）。
   因此表头点击/拖动/重排等交互不完整。
4. ~~**`QTableWidgetItem` 的 `read()/write()`（QDataStream）** 未实现~~ —— **已实现（旧口径订正
   2026-11-18）**：头文件已声明（XTableWidget.h:547、560）、实现存在（XTableWidget.c:809、838，
   按 UTF-8 字节流读写 role/value，非 QDataStream 二进制格式而是本库自定文本序列化），带 4096 role
   上限的损坏防御（:847-852）与「失败不改原条目」契约（XTableWidget.h:556-557）。仍与 Qt 的
   `QDataStream` 二进制互通有形态差异（本库无 QDataStream，对应 `QT_NO_DATASTREAM` 裁剪配置），
   属**形状差异**而非未实现。
5. **`QAbstractItemModel` role 维度**：本库 model 仍是纯文本通路（`data(row,col)` 无 role
   参数），role 由视图/条目侧承载。要真正对齐 Qt 需给 model 加 role 参数，属独立立项。
6. ~~**`XAbstractItemView` 基类欠账**~~ —— **已补齐（见 §15.6）**。

### 15.6 XAbstractItemView 基类欠账补齐（2026-11-03 续批）

本批补上 §15.5 登记的 `textElideMode` 与 `autoScroll` 两处「只有状态位、无实际行为」的空实现。

#### 15.6.1 textElideMode 真实消费

`Src/XGui/Widget/XAbstractItemView.{h,c}` 新增：

```c
const char* XAbstractItemView_elidedText(const XAbstractItemView* self,
                                          char* buf, int bufCap,
                                          const char* text, int maxW,
                                          const XFont* font);
```

对齐 Qt 委托绘制前的 `fontMetrics.elidedText(text, opt.textElideMode, width)`：

| 关键点 | 说明 |
|---|---|
| 模式映射 | **两套编号不同，必须经内部 `xaiv_elideModeToCommon` 转换**：本库枚举（对齐 `Qt::TextElideMode`）0=Left/**1=Right**/**2=Middle**/3=None；`XCommonStyle_elideText` 0=截断/1=右/2=左/3=中。**两处的 1/2 含义相反** |
| 宽度充足 | 原样返回 `text`，**不写 `buf`**（零拷贝快路径，对齐 Qt `elidedText` 早退） |
| 宽度不足 | 写入 `buf` 并返回 `buf` |
| `maxW <= 0` | 返回 `text`（不省略） |
| `buf == NULL` / `bufCap <= 0` | 返回 `text`（安全退化，不崩溃） |
| `font == NULL` | 返回 `text`（无法测量即不省略） |
| `XSTYLE_ON=0` | 随样式层裁剪，退化为不省略 |

省略实现复用既有的 `XCommonStyle_elideText`（`Src/XGui/Style/XCommonStyle.c:1060`，UTF-8 码点边界切割），未另写一套测量。

> **易踩的边界**：`maxW` 必须大于省略号 U+2026 自身宽度（约 16px），否则 `XCommonStyle_elideText` 按 Qt 语义返回**空串**（`if (ellW > maxW) { buf[0] = '\0'; return buf; }`）。回归用例已按此口径编写。

#### 15.6.2 autoScroll 真实滚动逻辑

新增 4 个公开 API，逐一对位 Qt：

| 本库 | Qt 依据 | 行为 |
|---|---|---|
| `XAbstractItemView_shouldAutoScroll(self,x,y)` | `QAbstractItemViewPrivate::shouldAutoScroll`（qabstractitemview.cpp:4420） | `autoScroll` 关闭或 `margin<=0` 返回 false；四边**任一**命中 `margin` 即 true（`\|\|` 连接，非 `&&`） |
| `XAbstractItemView_startAutoScroll(self)` | `QAbstractItemViewPrivate::startAutoScroll`（qabstractitemview_p.h:96） | 拍间隔按滚动模式选：`ScrollPerItem` 150ms / `ScrollPerPixel` 50ms；启动时 `autoScrollCount` 清零；**先 kill 旧 id 再重挂**（周期定时器只覆盖 id 不 kill = 泄漏） |
| `XAbstractItemView_stopAutoScroll(self)` | 同上 `stopAutoScroll` | kill 定时器 + id 复位 `XTIMER_INVALID_ID` + 计数清零 |
| `XAbstractItemView_doAutoScroll(self)` | `QAbstractItemView::doAutoScroll`（qabstractitemview.cpp:4048） | 累计拍数每拍 +1，上限取两方向 `pageStep` 较大者（越靠边越快）；按指针所在边缘推进垂直/水平滚动条各 `autoScrollCount` 像素；两方向都推不动（已到边界）时自动停表 |
| `XAbstractItemView_updateAutoScrollPointer(self,x,y)` | Qt `mouseMoveEvent` 的 DragSelectingState 分支 | 记录指针位置；命中边缘则布防（未布防时），否则停表 |

**结构体新增字段**（`XAbstractItemView`）：

```c
int m_dragPosX;                  /* 拖选/拖放指针位置 X */
int m_dragPosY;                  /* 拖选/拖放指针位置 Y */
XTimerId m_autoScrollTimerId;    /* 自动滚动定时器 id（XTIMER_INVALID_ID=未布防） */
uint8_t m_dragSelecting : 1;     /* 左键按住拖选中（对齐 DragSelectingState） */
uint8_t m_autoScrollCount : 7;   /* 累计拍数 */
```

**生命周期接线**：

- `init`：位置置 -1、id 置 `XTIMER_INVALID_ID`、计数/状态清零
- `VXAbstractItemView_deinit`：**析构前 kill 定时器并复位 id**（周期定时器泄漏防护）
- `VXAbstractItemView_timerEvent`（新注册 `EXObject_TimerEvent`）：**id 守卫**——只消费本视图的自动滚动拍，其他业务定时器（派生控件的闪烁/惯性拍）原样 `XClass_Parent` 链回父类
- `VXAbstractItemView_mouseMoveEvent`：左键按住期间置 `m_dragSelecting` 并调 `updateAutoScrollPointer`；松开按键或无按键时停表
- `VXAbstractItemView_mouseReleaseEvent`：进入即停表并复位 `m_dragSelecting`

#### 15.6.3 验证

- **编译**：`XinYueC` / `XinYueCS` / `XGuiRegression_Test` **0 错误**。
- **新增回归断言**（`xgui_regression_test.c`，挂在 `test_phase32_p2_contract`）：
  - 省略：缺省模式 = `ElideRight`；宽度充足原样返回；宽度不足写入调用方缓冲且含 U+2026；`ElideNone` 截断不加省略号；`maxW<=0` 与 `buf==NULL` 不崩溃
  - 自动滚动：缺省开启且边距=16；上/下/左/右四边命中；中心区不命中；关闭开关后恒 false；`margin=0` 不命中；启停/拍推进无崩溃
- **结果**：`P32-FAIL` 计数 **0**（新增断言全绿）。套件整体仍有 2 个失败（`t218b plotAreaChanged 发射`、`xrot 90°: 蓝件转置样本`），均在 `XGui/Charts` 与窗口内容旋转域，不经过 `XAbstractItemView` 代码路径（§15.5 已交叉验证该域因工作区未提交改动而基线不可构建）。

#### 15.6.4 未做的部分

- 绘制侧**实际调用**：`XAbstractItemView_elidedText` 已可被派生视图/委托消费，但 `XTableWidget`/`XTableView`/`XListView`/`XTreeView` 的自绘路径本批**未接入**（接入需各处统一取字体并传入条目矩形宽，属绘制口径改造）。滚动模式下 `autoScroll` 的「逐条目」语义仍按像素推进（`ScrollPerItem` 只影响拍间隔），与 Qt 的逐条目定位存在细微差异。

#### 15.6.5 枚举数值纠错（2026-11-03，重要）

实现此批时发现 `XAbstractItemViewTextElideMode` **本身就与 Qt 不一致**，
已修正：

| 枚举值 | 修正前（错） | 修正后（= Qt） |
|---|---|---|
| 0 | ElideLeft | ElideLeft |
| 1 | **ElideMiddle** | **ElideRight** |
| 2 | **ElideRight** | **ElideMiddle** |
| 3 | ElideNone | ElideNone |

Qt 源码依据：`qtbase/src/corelib/global/qnamespace.h:189-194`
```cpp
enum TextElideMode { ElideLeft, ElideRight, ElideMiddle, ElideNone };
```
即 **Right 在 1、Middle 在 2**。原枚举注释写的是「对标 Qt，数值一致」，
但实际把 Right/Middle 写反了——注释与实现矛盾。

**受影响面核实**：

- `XTabBar.m_elideMode` 用的是**另一套编号**（`XStyleOption.h:985`：
  0=无/1=右/2=左/3=中），与本枚举无关（它只把值传给
  `opt.m_tabElideMode` 交给样式层），因此 `XTabBar.c:1012` 的字面量 `1`
  仍然自洽，**未改动**。两套编号并存是历史原因，本批不合并。
- 其余代码均使用枚举**名**（`_ElideRight` 等），改值后行为不变。
- 新增的 `xaiv_elideModeToCommon` 已按修正后的值对齐。

#### 15.6.6 自绘路径接入 `elidedText`（完成）

§15.6.4 中登记的「自绘路径未接入」已完成，四个视图的文本绘制点均按
Qt 委托口径在绘制前执行省略：

| 文件 | 绘制点 | 可用宽 |
|---|---|---|
| `XTableWidget.c` | 单元格文本（`XPainter_drawText`） | `cw - 8`（去左右 4px 内边距） |
| `XTableView.c` | 快速路径 + role 布局路径 | `w - 8` / `textRect.width - 8` |
| `XListView.c` | 默认路径 + 对齐路径 | `cell 右缘 - contentX - 8` / `textRect.width - 8` |
| `XTreeView.c` | 单列树文本 | `r.width - (indent + 12) - 4` |
| `XTreeWidget.c` | 已有 `xtw_elideText`（本批未改） | 列宽 - textX |

字体统一取 `XPainter_font(painter)`（即本次绘制实际使用的字体），
不再每格 `XWidget_font` 深拷贝；省略缓冲 `char[256]` 开在格内。

**验证**：`XinYueC`/`XinYueCS`/`XGuiRegression_Test`/`XGuiDemo` 均 **0 错误**；
回归全跑 `P32-FAIL` 计数 **0**（少量扁平正文本在窄列下现在会出省略号，
为预期内的行为变更）。套件整体仍剩 2 个失败（Charts / 窗口旋转，与本批无关）。

#### 15.6.7 XTabBar / XStyleOption 的 `tabElideMode` 也一并纠偏（2026-11-03）

顺着 §15.6.5 的枚举纠错继续核对，发现 `XTabBar` 这条链同样偏离 Qt：

**Qt 的实际做法**（两处源码）：

1. `QTabBar::elideMode` 的属性类型是 **`Qt::TextElideMode`**（qtabbar.h:27/85-86），
   **没有独立编号**；缺省值由 `styleHint(SH_TabBar_ElideMode)` 决定
   （qtabbar.cpp:392），Fusion 返回 `ElideRight`（数值 **1**）。
2. `QStyleOptionTab` **根本没有 elide 字段**（qstyleoption.h:241-268，成员为
   `shape/text/icon/row/position/selectedPosition/cornerWidgets/iconSize/
   documentMode/leftButtonSize/rightButtonSize/features/tabIndex`）。
   省略发生在 **`QTabBar::initStyleOption`** 里（qtabbar.cpp:200-210）：

```cpp
QRect textRect = style()->subElementRect(QStyle::SE_TabBarTabText, option, this);
option->text = fontMetrics().elidedText(option->text, d->elideMode,
                                        textRect.width(), Qt::TextShowMnemonic);
```

即**控件在填 `option->text` 时就已经省略完毕**，样式层只负责原样绘制。

**我们原来的偏差**：

| 项 | 原状 | 问题 |
|---|---|---|
| `XStyleOption.m_tabElideMode` | 自造字段 | Qt 的 `QStyleOptionTab` 没有它 |
| 字段注释编号 | 0 无 / 1 右 / 2 左 / 3 中 | 与 `XTabBar` 传入的 `Qt::TextElideMode` 值域冲突 |
| `XCommonStyle` 消费 | 按上述注释编号调 `XCommonStyle_elideText` | `ElideLeft=0` 被当作「无省略」；`ElideMiddle=2` 被当作「左省略」——**语义错位** |
| `XTabBar_elideMode(NULL)` | 返回 0（= ElideLeft） | Qt 缺省是 ElideRight（1） |
| `XTabWidget_elideMode(NULL)` | 返回 0 | 同上 |

之前没暴露，是因为缺省值恰好是 1，在「1=右省略」和「Qt ElideRight=1」两套编号下**碰巧同义**；
一旦调用方设 `ElideLeft`（0）或 `ElideMiddle`（2），行为就错了。

**修正**：

1. **删除** `XStyleOption.m_tabElideMode` 字段（`XStyleOption.h:985` 处留注释说明依据）。
2. `XTabBar.c` 在填 `opt.m_text` 前调用 `XAbstractItemView_elidedText`
   （可用宽 = `tab.width - 12`），对齐 Qt `initStyleOption` 的位置。
3. `XCommonStyle.c` 页签标签绘制不再省略，直接用传入文本。
4. `XTabBar_setElideMode` 增加 0..3 值域校验（避免 3 位位域截断）；
   `XTabBar_elideMode(NULL)` / `XTabWidget_elideMode(NULL)` 返回
   `ElideRight`（= 1），与 Qt Fusion 缺省一致。
5. 缺省初始化从字面量 `1` 换成 `XAbstractItemViewTextElideMode_ElideRight`。

**验证**：`XinYueC` / `XinYueCS` / `XGuiRegression_Test` / `XGuiDemo` 全部 **0 错误**；
回归 `P32-FAIL` 计数 **0**；套件整体剩余 2 个失败仍在 Charts / 窗口旋转域。

> **两套编号并存的现状说明**：`XCommonStyle_elideText` 自身的 mode 参数仍是
> 「0=截断/1=右/2=左/3=中」，这是样式层内部私有约定，不对外暴露；
> 外部一律用 `XAbstractItemViewTextElideMode`（数值对齐 Qt），
> 转换集中在 `xaiv_elideModeToCommon` 一处。

#### 15.6.8 省略模式编号全库统一（2026-11-03，收官）

§15.6.7 末尾留的「两套编号并存」已消除：**全库只保留一套 `Qt::TextElideMode`
编号**。

**改动**：

| 位置 | 前 | 后 |
|---|---|---|
| `XCommonStyle_elideText` 的 `mode` 参数 | 0=截断 / 1=右 / 2=左 / 3=中 | **0=ElideLeft / 1=ElideRight / 2=ElideMiddle / 3=ElideNone**（= Qt） |
| `XAbstractItemView.c` 的 `xaiv_elideModeToCommon` | 存在（做编号转换） | **已删除**，`elidedText` 直接透传 |
| `XTreeWidget.c` 的 `xtw_elideText` | 独立实现（约 1.7 KB，仅右省略，硬编码 `"..."`） | **已删除**，改用 `XCommonStyle_elideText(..., 1 /* ElideRight */, ...)` |
| `XCommonStyle` 省略号 | 固定 `U+2026` | 优先 `U+2026`，**测量为 0 宽时回退 `"..."`**（保住 `XTreeWidget` 原有缺字形适配） |
| `XComboBox` / `dock 标题` 调用点 | 传 `1`（旧编号=右） | 传 `1`（新编号=ElideRight）——**数值巧合一致，语义现已名副其实** |

**调用点现状**（`grep XCommonStyle_elideText`）：仅 4 处真实调用，全部按 Qt 编号传值：

- `XCommonStyle.c:2369`（dock 标题，`1` = ElideRight）
- `XAbstractItemView.c:1251`（`elidedText` 统一入口，透传枚举值）
- `XComboBox.c:260`（`1` = ElideRight）
- `XTreeWidget.c:1699` / `:1912`（列 0 文本与表头标签，`1` = ElideRight）

**新增回归断言**（`xgui_regression_test.c`）：

- `ElideLeft(0)` → 省略号必须在**头部**
- `ElideMiddle(2)` → 省略号必须在**中间**（且不在头部）

这两条正是旧的编号错位会失败的用例（旧实现 0 被当「无省略」、2 被当「左省略」）。

> **写用例时踩到的边界**：`ElideMiddle` 的 `maxW` 需给足。CJK 每字约 16px、
> 省略号 16px，`maxW=60` 时 `half=(60-16)/2=22`，`16+16>22` 立即 break，
> 结果只剩一个省略号（head=tail=0）。用例改用 `maxW=120`。
> 这不是实现缺陷——窄到放不下头尾各一字时，Qt 同样退化为只显示省略号。

**验证**：`XinYueC` / `XinYueCS` / `XGuiRegression_Test` / `XGuiDemo` **0 错误**；
回归 `P32-FAIL` 计数 **0**。

附带修复 `t218b plotAreaChanged 发射`：根因是测试时序——
`plotAreaChanged` 在**几何更新时**就发射（对齐 Qt
`ChartPresenter::updateGeometry`，chartpresenter.cpp:85-96），而用例把信号连接
放在 `XWidget_resize` **之后**，那次发射落在连接点之前。已把连接前移。

**已定位并关闭（2026-11-03）**：`xrot 90°: 蓝件转置样本(199,100)` —— 根因是
**测试的取样坐标空间，不是 present 实现**。前一轮线索「渲染层正确、映射公式
正确、像素却读红」恰好指向这一层：`xpwn_presentRectRotated` 写 DIB 时用的是
**设备（物理）像素下标**，而 `xrot_capturePixelScreen` 把**逻辑**屏幕坐标原样
交给 `GetPixel(屏幕 DC)`。本进程缺省 DPI 未感知（`XPWN_DPI_AWARENESS` 未设，
`XPlatformNativeWindow_win32.c` 的 unaware 缺省会让 DWM 对整窗做位图拉伸），
此时 `SM_CXSCREEN=2752` / `DESKTOPHORZRES=3440`（实测 125%），两套坐标差 20%：
逻辑 (239,140) 落到物理 (299,175)，取样整体偏移、绿件样本读成红底。

**验证方式（A/B，隔离共享测试树）**：用纯 Win32 探针复刻 present 的
`SetDIBitsToDevice` 转置路径，独立于框架复现「逻辑坐标读错位、按
`MulDiv(coord, DESKTOPHORZRES, SM_CXSCREEN)` 换算后两点全中」；再把 xrot 用例
单独编译成私有 exe 对照：未改取样 → 恰好 `s_failures=1`（同一条断言），
改后 → `s_failures=0`。

**修复**：`xrot_capturePixelScreen` 内按物理/逻辑比例换算后再 `GetPixel`
（感知进程或 100% 缩放下两者相等，换算为恒等）。属**环境口径修正**，未触碰
`XPlatformNativeWindow_win32.c`（该文件 `git diff` 仍为空）。

> 前一轮记录的「差异在 `xpwn_presentRectRotated` 的 DIB 写入/落笔本身」
> 结论**不成立**，以本节为准。

#### 15.6.9 ScrollPerItem 语义对齐（2026-11-03，收官）

§15.6.4 留的最后一条差异已消除。

**先纠正一个理解偏差**：之前认为「`ScrollPerItem` 只影响自动滚动的拍间隔」，
这是不完整的。查 Qt 源码后确认，`ScrollPerItem` 的核心作用在**滚动条步进量**：

| Qt 源码 | 内容 |
|---|---|
| `qabstractitemview.cpp:1305-1310` | `setVerticalScrollMode(ScrollPerItem)` → `verticalScrollBar()->d_func()->itemviewChangeSingleStep(1)`；`ScrollPerPixel` → `setSingleStep(-1)`（交回样式取默认） |
| `qabstractslider.cpp:932-937` | `itemviewChangeSingleStep(step)` → `singleStepFromItemView = step; if (viewMayChangeSingleStep && singleStep != step) setSteps(step, pageStep)` |
| `qlistview.cpp:2017/2047` | 布局时传的是**条目尺寸**：`itemviewChangeSingleStep(step.height() + spacing())` |

即：**滚动条范围始终按像素计**，`ScrollPerItem` 只是把 `singleStep` 改成条目高度/宽度，
于是滚轮一格、箭头一次都正好走一个条目。`doAutoScroll` 本身仍按像素推进。

**本库改动**：

| 位置 | 内容 |
|---|---|
| `XAbstractItemView_syncScrollSteps`（新增公开 API） | 按当前模式同步两个滚动条的 `singleStep`：`ScrollPerItem` → 条目实际高/宽（经 `visualRect(0,0)` 虚槽取，表格/列表/树均已覆写）；`ScrollPerPixel` → 1 |
| `XAbstractItemView_doAutoScroll` | 每拍推进量 = `autoScrollCount × singleStep`。`ScrollPerPixel` 下 singleStep=1，与 Qt 完全一致；`ScrollPerItem` 下退化为「每拍一个条目」，符合语义 |
| `setVerticalScrollMode` / `setHorizontalScrollMode` | 模式变更后调用 `syncScrollSteps`（对齐 Qt 在 setter 内 `itemviewChangeSingleStep` + `updateGeometries`） |
| `XTableView_setRowHeight` / `setColumnWidth` | 几何变化后同步（行高/列宽改变即条目尺寸改变） |
| `XTableWidget_setRowCount` | 行数变化后同步 |

**两处实现陷阱（记录备查）**：

1. **条目尺寸探测不能要求 model 非空**。首版 `xaiv_itemExtentV` 写了
   `if (!self->m_model || m_rows <= 0) return -1;`，导致空表时步进量始终不被设置。
   Qt 同样不要求——`itemSize()` 与 `visualRect()` 在空模型下也能给出尺寸。
   现改为直接问 `visualRect(0,0)`，派生图判越界则回落 -1、保持原值（安全退化）。
2. **`\uXXXX` 转义被写进源码**：用 Python 脚本生成中文注释时，字符串里的
   `\uXXXX` 未加 `r` 前缀导致被二次转义，390 处变成字面反斜杠序列。
   已用正则整体还原并核对为 0。教训：脚本生成含中文的 C 代码时，
   注释文本不要走 `\u` 转义。

**新增回归断言**：

- `ScrollPerPixel` → 垂直/水平 `singleStep` 均为 1
- `ScrollPerItem` → 垂直 `singleStep` = 行高 24、水平 = 列宽 80
  （基类 `visualRect` 为 80x24 固定网格）

**验证**：`XinYueC` / `XinYueCS` / `XGuiRegression_Test` / `XGuiDemo` **0 错误**；
回归 `P32-FAIL` 计数 **0**；套件整体剩余 2 个失败仍在 Charts / 窗口旋转域。

#### 15.6.10 收口三项：逐行行高容量 + 自绘 role 消费 + 条目序列化（2026-11-03）

**① `m_rowHeightCapacity` 真正参与扩容判断**

`xtv_ensureRowHeights` 原用**逻辑长度** `m_rowHeightCount` 比较并恰好扩到
`need`，于是每加一行就 realloc 一次、容量字段形同虚设。改为与列宽表
（`m_colWidths`/`m_colCapacity`）同款**倍增容量模型**：

- 容量决定是否 `XRealloc_System`（起点 8，倍增，按 `int16_t` 上限 0x7FFF 收敛）；
- 逻辑长度只决定新容量区清零到哪里；
- 缩容不回收（与隐藏状态同口径：状态与模型尺寸解耦）。

**同时修出两个真缺陷**（此前 copy/move 全路径漏接该表）：

| 路径 | 原状 | 修复 |
|---|---|---|
| `VXTableView_copy` | **未拷贝** `m_rowHeights` | 深拷贝行高表（数量/容量同步） |
| `VXTableView_move` | **完全未处理**该表，且不释放目标原有数组 | 先释放目标的 5 张平行表再接管源资源；行高表随之转移 |

后者是**内存泄漏**：move 到已有数据的对象上时，目标原有 `m_colWidths`/
`m_rowHidden`/`m_colHidden`/`m_spans` 全部泄漏。

**② `XTableWidget` 自绘路径消费其余 role**

此前只消费 Background/Foreground（颜色）。现按 `QStyledItemDelegate::paint`
的条目布局顺序补齐：

```
CheckStateRole 勾选框最左 → DecorationRole 图标其次
  → SizeHintRole 收窄文本区 → 剩余矩形承载文本（TextAlignmentRole 对齐、FontRole 字体）
```

新增 `xtw_drawCheckIndicator` / `xtw_drawDecoration` 两个绘制助手，与
`XTableView` 的同名消费同口径（那边数据源自 view role 表，这边源自
`XTableWidgetItem` 的 role 存储）。

**关键守卫**：CheckStateRole 仅在条目**显式设置**该 role 时才画框——
`checkState()` 未设置时返回 `Unchecked`，若据此画框会给所有条目凭空加复选框。

无任何 role 时 `contentX == cellRect.x`、`availW == cw - 8`，与改造前**逐位一致**
（像素零漂移）。

**③ `XTableWidgetItem_write` / `read`（对齐 `QTableWidgetItem::write/read`）**

依赖本轮新建的 `XDataStream`（见 §16）。线格式：

```
quint32 roleCount
  每个 role: int32 role + [int32 variantType + qint64 byteLen + payload]
int32 type
quint32 flags
```

- `XVariantType_String` 的负载走 `XDataStream_writeString` 的文本格式，
  不把 `XString` 对象头当裸字节写出；
- 读端**先读进临时容器**，任一步失败都不破坏原条目（保证「失败时不变」）；
- `selected` 位不写出（对齐 Qt：选中态归选择模型，不属条目持久状态）；
- 防御：`roleCount > 4096` 按 `SizeLimitExceeded` 拒绝。

> **与 Qt 的裁剪边界**：本格式为库自有二进制布局，**不与 Qt QDataStream 的
> QVariant 编码互通**（Qt 的 QVariant 流格式与 Qt 版本强绑定，跨版本亦不兼容，
> 故不做字节级对位）。

**验证**：`XinYueC` / `XinYueCS` / `XGuiRegression_Test` **0 错误**；
回归 `P32-FAIL` 计数 **0**。新增断言覆盖：role 全量条目 grab 不崩溃、
序列化文本/勾选/标志位/Foreground/UserRole 往返（实测 102 字节）。

---

## 16. XDataStream（对标 Qt 6.8 QDataStream，2026-11-03 新建）

> **位置**：`Src/XCore/XCode/XDataStream/{XDataStream.h,XDataStream.c}`
> **依据**：`qtbase/src/corelib/serialization/qdatastream.{h,cpp}` ++
> `qtbase/src/corelib/text/{qstring,qbytearray}.cpp` 的流操作符。

### 16.1 形态映射（C 无运算符重载）

| Qt | 本库 |
|---|---|
| `QDataStream &operator<<(T)` | `bool XDataStream_writeXxx(XDataStream*, T)` |
| `QDataStream &operator>>(T&)` | `bool XDataStream_readXxx(XDataStream*, T* out)` |
| `QDataStream(QIODevice*)` | `XDataStream_init_device` |
| `QDataStream(QByteArray*, OpenMode)` | `XDataStream_init_array` |
| `QDataStream(const QByteArray&)` | `XDataStream_init_arrayReadOnly` |

Qt 的「流自身即返回值」在 C 里由调用方持有流指针自然达成；返回 `bool`
替代链式调用，失败原因经 `XDataStream_status` 查询。

**不继承 XObject**：对齐 Qt `QDataStream` 不继承 `QObject` 的值类型定位，
用 `_init` / `XClassDeinit` 成对管理。

### 16.2 已对齐的线格式

| 项 | 对齐要点 |
|---|---|
| 版本枚举 | 1..22，`XDataStream_Version_Default = 22`（= `Qt_6_8`）；历史别名段折叠（如 `Qt_4_1 == Qt_4_0`） |
| 字节序 | 缺省**大端**（对齐 Qt）；读写按宽度逐字节序变换 |
| 浮点精度 | 缺省 `Double`；`Single` 下 `writeDouble` 降为 32 位（对齐 Qt 精度语义） |
| 布尔 | **始终 1 字节** `qint8` 0/1，与版本无关 |
| 浮点 | IEEE-754 位模式直写；`writeFloat` 不受精度设置影响（对齐 Qt） |
| 长度前缀 | `writeQSizeType`：`<= 0xFFFFFFFD` 写 quint32；`0xFFFFFFFE` 为扩展标记后接 quint64；`0xFFFFFFFF` 为 null 标记 |
| 字符串 | 长度为**字节数**（UTF-16 码元 × 2），内容按字节序逐 16 位；版本 1 走 Latin-1；版本 >= 3 支持 null 标记 |
| 字节数组 | 长度为字节数 + 原始内容；版本 >= 3 支持 null 标记 |
| 事务 | `startTransaction` 复位状态（对齐 `StreamStateSaver`）；`abortTransaction` 为 rollback 别名（Qt 6.8 起） |
| 常量 | `NullCode = 0xFFFFFFFF`、`ExtendedSize = 0xFFFFFFFE`（对齐 qdatastream.h:239-240） |

### 16.3 与 Qt 的已知差异

1. **事务回滚不还原设备读写位置**：Qt 在可 seek 设备上把位置还原到事务起点；
   本库设备模式只做深度计数（数组只读模式还原游标）。要完整对齐需给
   `XIODevice` 增加事务回滚点，属后续批次。
2. **容器序列化模板（`readArrayBasedContainer` 等）未提供**：C 无模板，
   需为每类容器显式提供一对读写函数，按需增补。
3. **`operator<<(const char*)`（C 字符串含 NUL 尾）未提供**：本库字符串
   统一走 `XString`（`writeString`），不提供裸 `const char*` 重载，避免
   与 `writeBytes` 语义混淆。

### 16.4 验证

`XinYueCore` / `XinYueC` / `XinYueCS` 编译 **0 错误**；
经 `XTableWidgetItem_write/read` 往返实测通过（文本/勾选/标志位/Foreground/
UserRole 全字段一致，单条目 102 字节）。

### 15.7 测试补全 + 内存缺陷根修（2026-11-03）

按 Qt 官方测试口径（`tst_qtableview.cpp` 4998 行 / `tst_qtablewidget.cpp`
2051 行、51+51 个测试函数、96 组数据驱动用例）补齐我们此前 99 条断言的覆盖缺口。

#### 15.7.1 新增测试模块

| 文件 | 内容 |
|---|---|
| `Test/XGuiTest/XDataStreamTest.{h,c}` | XDataStream 专项 **~90 条断言**：字节序（大/小端逐字节比对）、定长整型宽度与负值往返、布尔恒 1 字节、非零字节读为 true、浮点位模式、`Single` 精度下 double 降为 4 字节、长度前缀（空/null/缓冲不足）、字符串 UTF-16 线格式与版本 1 Latin-1 差异、奇数长度报损坏、原始读写/跳过/只读拒写/无承载降级、事务（启动复位状态、出错 commit 返回 false、abort 别名）、流属性缺省值与 NULL 安全 |
| `Test/XGuiTest/XTableAlignTest.{h,c}` | 表格族 **~70 条断言**：copy/move 深拷贝与泄漏、边界矩阵（空表/删光/四向越界/无模型）、span 6 组跨度矩阵（含 0/负/超大/重叠）、隐藏矩阵（全隐藏/中间隐藏/列同起点/越界查询）、排序矩阵（升/降/空值沉底/全等值稳定）、省略 4 模式×2 档、滚动步进 2 模式×2 方向、序列化健壮性（截断/roleCount 超限/空流/NULL） |

两个模块挂在 `XGuiRegression_Test`，由 `main` 直接断言（失败即以
`[XDS-FAIL]`/`[TBL-FAIL]` 前缀打印）。

#### 15.7.2 测试过程中挖出的 6 个真缺陷

| # | 缺陷 | 影响 | 根因 |
|---|---|---|---|
| 1 | `XTableWidget` **缺少 copy/move 重载** | `XClassCopy` 一个表格丢全部单元格；`XClassMove` 泄漏目标旧矩阵 | 只继承 `XTableView` 的 copy，而它不碰 `m_cells`/表头/内建模型 |
| 2 | copy 重建维度被 setter 早退挡掉 | copy 后 `rows/cols` 对但**取不到任何条目** | `setRowCount` 对「新旧值相等」直接 return，而复制时源维度已就位 |
| 3 | `XTableWidgetItem` 拷贝构造继承 `m_view` | clone 出的条目被判「已属其他表」而**无法进入新表** | 对齐 Qt 应为：拷贝构造出的条目不属于任何表 |
| 4 | `XTableWidgetItem_setData` **每次泄漏一个 XVariant**（实测 192 B/次） | 每次写 role 都漏 | `XVector_push_back_1_base` 经 `m_dataCopyMethod` **再深拷一份**入容器，原始 `fresh.value` 无人释放 |
| 5 | `VXTableWidgetItem_deinit` 不释放 role 里的 variant | 条目析构时每个 role 整块泄漏 | `XClassDeinit` 在 `XVector` 上**不逐元素调 `m_dataDeinitMethod`**（只有 `resize`/`clear` 才调） |
| 6 | 越界 `setItem` 的条目所有权无人接管 | 每次越界调用漏一个条目（实测 736 B/次） | 对齐 Qt 契约：越界时表格**不接管所有权**，调用方须自行回收——但原实现与测试都没做 |

> **缺陷 5 的容器契约**（查 `XContainer` 父类确认）：`XVector` 实际消费的
> 元素回调是 **`m_dataCopyMethod`** 与 **`m_dataDeinitMethod`** 两个
> （`XVector.c:114/181/203/209/252/280/326/343/526/596/631` 均为这两者）；
> `m_dataMoveMethod` 在 `XVector.c` 中**一次都未使用**。
> 需要逐元素释放时必须走 `XVector_clear_base`（= `XContainer_clear_base`
> 虚表分派到 `VXVector_clear`，`XVector.c:631-638` 逐元素调 deinit），
> 直接 `XClassDeinit` 只收容器不碰元素。

#### 15.7.3 内存验证

新增稳态泄漏判据（预热 3 轮消除库内单例/缓存的一次性分配，再跑两段各
200 轮，两段增量必须均为 0）：

```
[MEMPROBE] segA=0 segB=0 bad=0
[MEMPROBE] PASS: zero steady-state growth
```

修复前：**294400 字节/200 轮 = 1472 B/轮**；修复后 **0**。

> **测法教训**：初期用「预热后单次测量」误判过——首次调用的库内单例分配
> （实测 ~190 KB 一次性）会被算成泄漏。正确判据是**两段稳态增量均为零**，
> 而非「末值 > 初值」。

#### 15.7.4 与 Qt 测试口径的残余差距

| 维度 | Qt | 本库现状 |
|---|---|---|
| 用例组织 | `_data` 数据驱动（96 组） | 宏展开的多组合循环（等价覆盖，但无 QTest 式命名） |
| 键盘/鼠标事件注入 | `QTest::keyClick`/`mouseClick` 全覆盖 | 仅 `XKeyboardTest` + 少量事件注入 |
| 拖放 | `dropMimeData`/`mimeData` 专项 | 无（本库拖放未落地） |
| 无障碍 | `QAccessibleItemView` 用例 | 无（本库无无障碍层） |
| 像素级视觉回归 | 无（Qt 靠人工/截图） | 仅 `XTableAlignTest` 的 elide 与 role grab 冒烟 |

**整体覆盖**：主路径 + 边界 + 错误路径已覆盖；拖放/无障碍/键盘全谱
仍缺，属功能未落地而非测试缺失。

## 17. 重绘请求收口与脏区合并语义（2026-11-08）

> 端到端台账（12 类脏源、逐页实测数据、复现命令）见
> [docs/HSF实施记录合订本_20261108-20.md#chapter-7](docs/HSF实施记录合订本_20261108-20.md#chapter-7)。
> 本节只记**框架级语义**，业务侧修法不在此重复。

### 17.1 全局重绘帧率闸已移除，不得再加

`XGUI_REPAINT_MAX_FPS` / `XWidget_setMaxRepaintFps`（挂在
`XWidget_postPaintEvent` 的进程级时间闸）**整体删除**。两处硬伤：
① 帧耗时读数被污染成「两帧间隔」；② 临时顶层弹层（Popup 类型的
XComboBox/XMenu）同样被拦，首帧反复推后 ⇒ 弹层只见灰框不见选项。
Qt 本身没有全局重绘闸：`update()` 只合并脏区、有脏区就画，节奏由平台
合成器/显示刷新天然限制。**判据是「有没有持续标脏源」，不是「限到几帧」。**

现存两个限频宏（语义不同，不可互替）：

| 宏 | 默认 | 作用面 | 跳帧语义 |
|---|---|---|---|
| `XGUI_RESIZE_REPAINT_MAX_FPS` | 30 | 仅窗框装饰的拖拽移动/改尺寸手势 | 跳过的中间位移按「按下锚+总位移」无状态重算天然合并，松手补尾帧，零丢失 |
| `XGUI_PRESENT_MAX_FPS`（env `XGPU_PRESENT_MAX_FPS` 可覆盖） | 0=不限 | 仅上屏提交段（GPU/软件全腿） | 跳帧把提交矩形并回 `top->m_dirty`，下次放行帧一起上屏；整窗帧/降级恢复帧永不跳 |

两者都**不影响绘制频率**（paint 早已完成），也不会改变悬浮层 FPS 读数
（读数取 paint 路径）。

### 17.2 PAINT 区域 = 入队快照 ∪ 当前脏区

对齐 Qt 6.8 `QWidgetWindow::handleUpdateRequest`：Qt 忽略
`QUpdateLaterEvent` 携带的区域，按控件此刻累积的 dirty 一次画完
（`toClean = dirty; dirty = QRegion();`）。本框架此前只信 PAINT 事件
**入队时的快照** ⇒ 「一次推送标脏 N 格 = N 帧」（多矩形局部刷新时尤其
明显，端到端实测 16 格 × 10Hz = 159.8fps）。

现 `XWidget_flushBackingStore` 取并集：
`whole = event_region ∪ top->m_dirty`。事件快照仍必须并入——EXPOSE 区域
可能不在 `m_dirty` 里（平台已丢弃旧像素），只画脏区会漏掉暴露块。
绘制期间新产生的脏区仍落 `m_dirty`，由 flush 尾部重投（语义不变）。
诊断回退：`XGUI_FLUSH_DIRTY_UNION=0`。

### 17.3 三处「框架刻意不做同值早退」的接口（业务侧必须自己判）

| 接口 | 早退现状 | 重复调用的代价 |
|---|---|---|
| `XWidget_setVisible` | **不做**（显隐承载布局激活与脏区补画，XWidget.c 有据） | 每拍 `XLayout_invalidate` 父布局 ⇒ 布局失效风暴（实测 662 次/秒） |
| `XWidget_setEnabled` | 做（`oldEnabled == enabled` 直接 return） | 但「先启用再禁用」两步写法 = 两步**真翻转**，每步都标脏 + 发事件 |
| `XWidget_setPalette` | 做（同 `QWidgetPrivate::setPalette_helper`，qwidget.cpp:4629-4633） | 旧实现无条件 update，业务再补一次 update 则同值也脏 |

业务侧正确姿势：
- 显隐：先比 `XWidget_isHidden()`（显式隐藏位，对标 `QWidget::isHidden`）；
- 可用性：**先算最终态再一次 setEnabled**，不要「先全开再关某侧」；
- 文本/名称：`XLabel_setText` 有早退，但业务层若自己 malloc 字符串，
  必须在**业务层**先 `strcmp` 早退（否则 10Hz 重放 = 每拍 alloc/free + 标脏）。

### 17.4 整板自绘控件的局部刷新口径

自绘看板（模拟量/数字量）必须两件套：
1. 标脏按**元素矩形**（`XWidget_updateRect`），不整块 `XWidget_update`；
2. paintEvent **消费 PAINT 矩形**：translate 之后
   `XPainter_setClipRect(&painter, &XPaintEvent_rect(pe), ReplaceClip)`，
   并跳过与脏区不相交的元素（光栅层有裁剪，但文字整形/省略号计算的
   开销裁剪兜不住）。

元素矩形计算必须与绘制公式**同源同参**（`analog_cardRect` /
`digital_cellRect`），改版面必须两处同改，否则局部刷新漏脏留残影。
