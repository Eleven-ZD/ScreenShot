# Windows 截图工具架构设计

## 产品目标

做一款平时驻留在 Windows 托盘、按全局快捷键即可截图的工具。用户完成选区后，可以在同一个工作流里标注、复制、保存、贴图、识别文字，也可以从该选区启动长截图或录屏。功能覆盖以 PixPin 的公开清单为参照，界面和交互细节采用项目自己的设计。 [PixPin 功能清单](https://pixpin.cn/features/)

首要体验是常驻开销小、快捷键响应快、截图像素位置准确。首发功能在普通用户权限下本地运行，基础工作流无需登录和联网。截图和录屏由用户主动触发，录制时显示状态及停止入口。截图历史默认关闭，用户主动保存的文件存放在所选目录。

首发以 Windows 11 x64 为主验收平台，Windows 10 22H2 x64 列为兼容验证目标，结果决定发布时标注的支持范围。macOS、Linux、ARM64、账号系统和云同步留待后续产品决策。

## 技术路线

| 方案 | 优势和成本 |
| --- | --- |
| C++20 + Win32 | 可以直接使用 Win32、WinRT、COM 和 DirectX。能精细控制窗口、采集和进程生命周期，需要维护选区交互、自绘控件和资源管理。 |
| Rust + Win32 | 复用相同的 Windows 接口，应用逻辑可以用安全 Rust。需要封装原生窗口和图形调用，Windows 图形示例通常需要移植。 |
| C# + WPF | 设置、历史等标准界面开发快。截屏、图形和覆盖窗口仍需要处理 Windows 原生互操作。 |
| C++ + Qt | 有成熟的跨平台控件。截图、系统快捷键和录屏依然要按操作系统适配，还需维护 Qt 的部署依赖。 |

已选定 **C++20 + Win32**。使用 MSVC、CMake 和 Windows SDK 构建。C++/WinRT 用于 Windows Runtime 接口，原生接口和系统资源采用 RAII 管理生命周期。第三方依赖按功能加入并在构建配置中锁定版本。

| 用途 | 首选组件 |
| --- | --- |
| 托盘、全局快捷键和设置 | Win32、`RegisterHotKey`、原生控件 |
| 屏幕和窗口采集 | Windows Graphics Capture（WGC）、Direct3D 11 |
| 覆盖层、标注、文字和贴图合成 | Direct2D、DirectWrite、DirectComposition |
| 图像编码和剪贴板 | WIC、Windows 剪贴板 |
| 离线文字识别和二维码 | Tesseract `tessdata_fast` 简体中文与英文模型，二维码使用 ZXing-C++ |
| MP4 和音频 | Media Foundation H.264/AAC、WASAPI 系统回环及麦克风采集 |
| 动图导出 | GIFLIB、libwebp |

Windows 技术参考。 [全局热键](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-registerhotkey) · [WGC 桌面互操作](https://learn.microsoft.com/en-us/windows/win32/api/windows.graphics.capture.interop/nn-windows-graphics-capture-interop-igraphicscaptureiteminterop) · [Direct2D 与 Direct3D 互操作](https://learn.microsoft.com/en-us/windows/win32/Direct2D/direct2d-and-direct3d-interoperation-overview) · [DirectComposition](https://learn.microsoft.com/en-us/windows/desktop/directcomp/basic-concepts) · [WIC](https://learn.microsoft.com/en-us/windows/win32/wic/-wic-about-windows-imaging-codec)

识别和媒体技术参考。 [Tesseract 语言模型](https://github.com/tesseract-ocr/tessdata_fast) · [ZXing-C++](https://github.com/zxing-cpp/zxing-cpp) · [Media Foundation H.264](https://learn.microsoft.com/en-us/windows/win32/medfound/h-264-video-encoder) · [WASAPI 回环](https://learn.microsoft.com/en-us/windows/win32/coreaudio/loopback-recording) · [GIFLIB](https://giflib.sourceforge.net/gif_lib.html) · [libwebp](https://github.com/webmproject/libwebp)

## 运行结构

```mermaid
flowchart LR
    A[托盘与快捷键] --> B[截图会话]
    C[屏幕与窗口采集] --> B
    B --> D[底图与选区]
    D --> E[标注文档]
    D --> F[长图拼接]
    D --> G[区域录屏]
    C --> F
    C --> G
    F --> E
    E --> H[贴图、识别、剪贴板与文件]
    G --> I[MP4、GIF 或 WebP]
```

| 模块 | 职责和边界 |
| --- | --- |
| 应用外壳 | 单实例、托盘和热键注册、快捷键冲突提示、设置、退出。常驻时依赖系统消息唤醒。 |
| 会话控制 | 串联采集、选区、编辑与输出。同一时刻只有一个主动截图或录屏会话，已有贴图可同时显示。取消或失败后释放会话资源并回到待机。 |
| Windows 平台与采集 | 显示器拓扑、DPI、窗口定位、WGC 会话、D3D11 纹理、各屏画面元数据和错误处理。以显示器、窗口及采集时间等数据向上游描述帧。 |
| 覆盖层与渲染 | 每屏一个选区窗口，支持框选、吸附、放大和取色。合成器用于编辑预览、贴图渲染和最终导出。 |
| 标注文档 | 保存原图引用、裁剪与遮罩、标注对象及撤销/重做记录。对外用统一图像坐标描述笔画和文字。 |
| 功能服务 | 长图拼接、录制、离线识别、文件和剪贴板输出。各服务消费同一套图像数据，并按功能配置有界缓存。 |

应用首发使用一个进程。UI 线程接收窗口消息和用户输入，通过消息提交状态变更与工作结果。图形任务由有明确所有权的线程提交 D3D11 即时上下文工作。帧到达回调只通知或移交短期有效的帧，保留的底图复制到应用持有的纹理后立即归还捕获帧。OCR、长图匹配、编码和文件读写在后台执行。

按功能首次使用初始化 GPU 资源、OCR 模型和媒体编码器。截图结束时释放采集源与全屏纹理，贴图仅保留自身所需图像。OCR 模型可随空闲卸载，录制和长图预览设独立队列上限。

## 核心流程

### 截图与窗口吸附

1. 全局热键开启会话。枚举显示器和可见顶层窗口，按显示器抓取底图，收到帧后再显示选区覆盖层。静态截图取得底图后关闭 WGC 会话。
2. 全局选区使用虚拟桌面物理像素坐标，允许负坐标。每屏覆盖层分开做 DPI 布局，跨屏选区按与各屏相交的矩形取像素，桌面布局空隙在 PNG 中保持透明。窗体采用 Per-Monitor DPI Awareness V2。HDR 源记录其像素格式和色彩信息，输出常见 SDR 格式之前做色调映射。 [Microsoft 多屏 DPI 指南](https://learn.microsoft.com/en-us/windows/desktop/hidpi/high-dpi-desktop-application-development-on-windows) · [Microsoft 截屏与 HDR 指南](https://learn.microsoft.com/en-us/windows/apps/develop/media-authoring-processing/screen-capture)
3. 顶层窗口吸附直接使用选区显示前缓存的窗口边界和堆叠顺序，产物为屏幕当时可见的像素。需要独立窗口画面的用户可以从托盘选择活动窗口抓取，由 WGC 直接采集窗口。控件吸附在第二阶段从目标窗口的 UI Automation 子树异步查找，等待期间继续提供窗口级吸附和手动选区。 [Microsoft UI Automation 坐标说明](https://learn.microsoft.com/en-us/windows/desktop/WinAuto/uiauto-screenscaling)
4. 选区支持拖动、调整、取消，以及复制、保存、贴图。目标关闭、显示器重排或 GPU 设备丢失时，退出受影响的会话并提示。若确认主采集实现存在可复现的显示器兼容问题，再为对应的显示器场景评估 DXGI Desktop Duplication。 [Microsoft Desktop Duplication API](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/desktop-dup-api)

### 标注、贴图和输出

预览和编辑使用同一份标注文档。矩形、椭圆、箭头、画笔、荧光笔、文字、序号和马赛克作为可变更的标注对象，复制和文件输出合成当前结果。选择 OCR 与扫码时默认以原始选区像素识别，已有标注会保留在编辑视图中。

完成贴图后可置顶显示、拖动、缩放和调整透明度，进入编辑可继续标注。复制的图片可直接贴图，第二阶段扩展到纯文本与颜色、旋转、鼠标穿透和恢复最近关闭的贴图。恢复列表只在应用运行期间保留。启用穿透后通过托盘命令恢复交互。

剪贴板在被其他应用占用时短暂重试，失败后保留内容并提示用户重试。文件输出先在目标文件所在目录写临时文件，编码成功后再更名或按已确认的覆盖规则替换。编码失败或用户取消时保留原文件。

### 长截图、OCR 和录屏

- **长截图。** 固定采集区域，使用连续帧的重叠部分沿一个轴拼接，提供预览和裁剪。先交付手动纵向滚动，再加入自动竖向滚动和手动横向滚动。匹配置信度不足时停在已拼接位置，提示用户减慢滚动或回到上一个有效位置。分块缓存和输出，长图达到配置上限时明确给出已完成部分。 [PixPin 长截图工作流](https://pixpin.com/zh-hans/docs/screenshot/long-screenshot)
- **OCR 和扫码。** 首版离线识别简体中文与英文，返回文本、置信度和文本框。结果面板支持查看和复制，贴图选字日后复用文本框。二维码复用同一裁剪输入，结果由用户查看或复制。识别支持取消，过期结果在返回时丢弃。
- **录屏。** 先交付单显示器内的区域录制，默认 1080p 以内、30 帧每秒。视频和可选的系统声音、麦克风通过统一时间基准对齐。MP4 按 H.264/AAC 编码，硬件可用时启用硬件编码，并保留系统软件编码路径。录制写入临时媒体文件，结束后提供预览及 MP4、GIF、WebP 导出，动图导出允许降采样。控制条等自有窗口使用系统提供的排除能力，尊重系统录制提示和采集权限。临时文件编码失败时保留可重试的已完成录制结果。 [Media Foundation 硬件转换](https://learn.microsoft.com/en-us/windows/win32/medfound/mf-readwrite-enable-hardware-transforms) · [Microsoft 录制控制窗口排除](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setwindowdisplayaffinity)

## 交付范围

| 阶段 | 可交付范围 |
| --- | --- |
| 第一阶段，基础版本 | 托盘与热键、矩形选区、窗口和全屏截图、跨屏和混合 DPI、放大镜与取色、常用标注及撤销重做、剪贴板、PNG/JPEG 快速保存、基础置顶贴图。 |
| 第二阶段，完整首发 | 控件吸附、自由形状及多窗口选区、增强贴图、简中英文 OCR、二维码、长截图、区域录屏、MP4/GIF/WebP 输出。 |
| 后续扩展 | 截图历史、贴图恢复跨重启、动态贴图、自动打码、录屏剪辑、键鼠指示和摄像头画中画。文档和表格还原、公式识别、翻译、智能擦除、云同步单独估算。 |

默认设置存放在当前用户的本地应用数据目录，使用带版本号的 JSON 格式和原子替换。便携发布保留免安装运行，只有启用便携配置时才把设置和缓存写到指定的可写目录。基础流程、注册热键和快捷保存均可在普通权限下使用。

## 验收与实现细化

首轮性能指标为设计目标。以 Windows 11 x64、集成显卡、单个 1920×1080 显示器为基准，无贴图和后台任务时的私有工作集不超过 50 MB，托盘进程就绪后从收到热键到选区可交互的 P95 不超过 150 ms。首次采集与连续采集分别报告。另行记录混合 DPI 双屏、4K、HDR、长图和录屏的内存与延迟。

功能验收覆盖快捷键冲突、跨屏裁剪、DPI 变更、HDR 导出、撤销重做、贴图穿透、剪贴板占用、显示器拔出、OCR 取消、长图匹配失败和录制中断。录屏另验收音画同步、软件编码和磁盘空间不足时的退出。测试用例及运行范围在执行之前提交用户确认。

由实施阶段细化可配置默认快捷键、编辑器布局、依赖版本、导出预设、缓存预算、测试机器与采样次数。先验证热键到首帧、混合 DPI 坐标及贴图透明合成，再展开编辑器和进阶服务。设计评审确认后进入实施计划阶段。
