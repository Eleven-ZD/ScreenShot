# Windows 截图工具第一阶段 Implementation Plan

> **实施方式** 方案获批后按勾选项逐项实施。选用单会话时使用 `superpowers:executing-plans`，选用分任务评审时使用 `superpowers:subagent-driven-development`。

**目标** 交付一个可从 Windows 托盘启动的基础版本，完成快捷键截图、跨屏框选、标注、复制、PNG/JPEG 保存和置顶贴图。

**架构** Win32 UI 线程负责窗口和输入，图形线程独占 D3D11 即时上下文，后台 I/O 线程负责编码和文件。冻结画面进入同一份标注文档，预览、剪贴板、保存和贴图使用同一合成路径。

**技术栈** C++20、MSVC、CMake、Windows SDK、C++/WinRT、WGC、D3D11、Direct2D、DirectWrite、DirectComposition、WIC。

**设计依据** [Windows 截图工具架构设计](../specs/2026-12-29-windows-screenshot-design.md)。长截图、OCR、控件吸附和录屏依赖第一阶段的采集与图像接口，各自进入第二阶段的实施计划。

## 全局约束

- Windows 11 x64 为主验收平台，Windows 10 22H2 x64 列为兼容验证目标。使用普通用户权限，无需登录或联网，单进程、单实例。
- 无贴图和后台任务时私有工作集目标 ≤ 50 MB，托盘进程就绪后从收到热键到选区可交互的 P95 目标 ≤ 150 ms。分别记录首次与连续采集，混合 DPI 双屏、4K 和 HDR 单独记录。
- 屏幕和图像几何使用物理像素、左上包含右下排除的矩形，支持负坐标。UI 使用当前显示器 DIP。第一阶段建议让输出合成上限为单边 16,384 像素和总计 64 Mi 像素，超出时保留选区并提示缩小。
- 建议默认截图快捷键为 `Ctrl+Alt+S`，快速保存格式为 PNG。PNG 保留透明空隙，JPEG 用白色背景并以 0.92 质量保存。用户显式保存时才写入图片文件。
- 使用 Windows SDK，自带 Windows.Data.Json 解析设置。建议工具链为 Visual Studio 2022、Windows SDK 10.0.26100.0 和 CMake ≥ 3.25。已找到 VS 2022 Build Tools 和 SDK，当前 PowerShell 的 `PATH` 中未发现 CMake，实施前需定位可用的 CMake。
- 本方案批准之后才开始增改源文件。每批功能测试的范围、环境和预计操作先列给用户，确认后执行。Git 提交需要用户另行许可。

## 文件与代码范围

当前只有设计文档。下列源文件均为新增，**每个文件从第 1 行到 EOF**。表中列出的类型、函数和构建目标用于定位各文件的关键代码段。`CMakeLists.txt` 和 `tests/Phase1Tests.cpp` 在各任务分批补入目标和用例，其余文件按所属任务创建。

| 任务 | 文件路径 | 关键代码段或配置段 |
| --- | --- | --- |
| 1 | `.gitignore`、`CMakeLists.txt`、`CMakePresets.json` | 构建输出规则、`ScreenshotTool` 与 `Phase1Tests` 目标、`windows-x64` 配置 |
| 1 | `src/app/ScreenshotTool.manifest`、`src/app/Resources.rc`、`src/app/Main.cpp` | `asInvoker` 与 `PerMonitorV2`、应用资源、`wWinMain` 到消息循环 |
| 1 | `src/app/TrayApp.h`、`src/app/TrayApp.cpp` | `class TrayApp` 到 `HandleMessage`、`ApplyHotkey`、托盘菜单命令 |
| 1 | `src/app/Settings.h`、`src/app/Settings.cpp` | `struct Settings` 到 `LoadSettings`、`SaveSettings` |
| 1 | `src/io/AtomicFile.h`、`src/io/AtomicFile.cpp` | `class AtomicFile` 到 `Create`、`Commit` 与析构清理 |
| 1 | `src/core/Result.h`、`tests/Phase1Tests.cpp` | `Failure` 与 `Result<T>`、测试入口及用例注册 |
| 2 | `src/core/Geometry.h`、`src/core/Geometry.cpp` | `PointPx`、`RectPx`、`TilePlacement` 到 `MakeSelection`、`PlanTiles` |
| 2 | `src/capture/DesktopTopology.h`、`src/capture/DesktopTopology.cpp` | `MonitorInfo`、`WindowCandidate` 到 `ReadDesktopTopology`、`FindSnapTarget` |
| 2 | `src/graphics/GraphicsWorker.h`、`src/graphics/GraphicsWorker.cpp` | `GraphicsDevice`、`class GraphicsWorker` 到 `Post`、设备创建与重建 |
| 2 | `src/capture/ScreenCapture.h`、`src/capture/ScreenCapture.cpp` | `CaptureRequest`、`CaptureSnapshot`、`class ScreenCapture` 到 `TakeSnapshot`、`Cancel` |
| 3 | `src/app/CaptureSession.h`、`src/app/CaptureSession.cpp` | `CaptureCommand`、`CaptureSession` 到 `Start`、`Cancel`、`OnTopologyChanged` |
| 3 | `src/ui/SelectionOverlay.h`、`src/ui/SelectionOverlay.cpp` | `OverlayViewState`、`SelectionOverlay` 到 `Show`、`Present`、`Close` |
| 3 | `src/graphics/ImageTypes.h`、`src/graphics/ImageRenderer.h`、`src/graphics/ImageRenderer.cpp` | `CpuImage`、`ImageSource` 到 `DrawBase`、`ReadPixel`、`RenderSdr`、`DetachBase` |
| 4 | `src/editor/AnnotationDocument.h`、`src/editor/AnnotationDocument.cpp` | 标注类型、`DocumentView`、`AnnotationDocument` 到 `Add`、`Replace`、`Remove`、`Freeze` |
| 4 | `src/ui/AnnotationToolbar.h`、`src/ui/AnnotationToolbar.cpp` | `EditorAction`、`AnnotationToolbar` 到工具切换、快捷操作和文字输入 |
| 5 | `src/io/ImageExport.h`、`src/io/ImageExport.cpp` | `ImageFormat`、`EncodePng`、`SaveImage`、`MakeQuickSavePath` |
| 5 | `src/io/ClipboardImage.h`、`src/io/ClipboardImage.cpp` | `ClipboardPayload`、`BuildClipboardPayload`、`TryWriteClipboard`、`CopyClipboardImageData`、`DecodeClipboardImage` |
| 6 | `src/ui/PinWindow.h`、`src/ui/PinWindow.cpp` | `PinAsset`、`PinWindow` 到 `Show`、`SetOpacity`、`SetZoom` 与关闭释放 |
| 6 | `src/app/CaptureMetrics.h`、`src/app/CaptureMetrics.cpp` | `CaptureTiming`、`CaptureMetrics` 到 `Record`、`WriteReport` |

## 评审重点

1. 左侧副屏、纵向屏和显示器之间的空隙不会导致跨屏取错像素。任务 2 的 `CrossMonitorCrop` 和任务 3 的双屏实测覆盖。
2. 取帧被取消、超时或设备丢失之后，旧帧不会进入新会话。任务 2 的回调收尾和任务 3 的 `StaleCaptureResult` 覆盖。
3. 快捷键冲突、设置损坏和设置写入失败时，托盘可用且保留原快捷键或提供改键入口。任务 1 的设置和热键测试覆盖。
4. 快速保存同名、目标文件被占用、剪贴板暂时被占用期间，输出可重试，原图和标注仍在。任务 5 的 `ExportKeepsOriginalOnFailure` 和剪贴板实测覆盖。
5. 贴图关闭或截图后会话结束，只释放对应资源，其他贴图继续显示。任务 6 的多个贴图、设备重建和内存实测覆盖。

## 任务 1 · 可启动的托盘和设置

**文件** `CMakeLists.txt`、`CMakePresets.json`、`.gitignore`、`src/app/ScreenshotTool.manifest`、`src/app/Resources.rc`、`src/app/Main.cpp`、`src/app/TrayApp.h/.cpp`、`src/app/Settings.h/.cpp`、`src/io/AtomicFile.h/.cpp`、`src/core/Result.h`、`tests/Phase1Tests.cpp`。

**接口** `struct Failure { HRESULT code; std::wstring message; };`，`template<class T> using Result = std::variant<T, Failure>;`。`struct Hotkey { UINT modifiers; UINT virtualKey; };`，`struct Settings { Hotkey captureHotkey; std::filesystem::path saveDirectory; };`。`AtomicFile` 只可移动，`Create` 为静态方法。

```cpp
Settings LoadSettings(const std::filesystem::path& path);
HRESULT SaveSettings(const std::filesystem::path& path, const Settings& settings);
Result<AtomicFile> AtomicFile::Create(const std::filesystem::path& destination);
const std::filesystem::path& AtomicFile::TempPath() const noexcept;
HRESULT AtomicFile::Commit(bool overwrite);
int TrayApp::Run(HINSTANCE instance, bool portable);
HRESULT TrayApp::ApplyHotkey(Hotkey requested);
```

- [ ] 增加 CMake 的 `ScreenshotTool` 图形界面目标和 `Phase1Tests` 测试目标。`windows-x64` 使用 `Visual Studio 17 2022`、`x64`，构建目录 `out/build/windows-x64`。`windows-x64-debug` 和 `windows-x64-release` 构建预设分别选择 Debug、Release。启用 CXX 和 RC，在资源文件中嵌入 DPI/权限清单，避免链接器另行生成同一 ID 的清单。调试和发布构建使用 MSVC C++20、Unicode 和 `/utf-8`，托盘初版使用系统图标。
- [ ] 在 `Phase1Tests.cpp` 增加 `SettingsDefaults` 与 `SettingsRoundTrip`。分别断言缺失、破损或不支持版本的文件读取默认值，合法的非默认热键及包含中文的路径写入后往返一致。测试使用隔离临时目录。
- [ ] 在 `Settings.cpp` 使用 Windows.Data.Json 保存 UTF-8 JSON，键为 `version`、`captureHotkey.modifiers`、`captureHotkey.virtualKey`、`saveDirectory`，当前数据版本为 1。常规配置位于 `%LOCALAPPDATA%\ScreenshotTool\settings.json`，`--portable` 模式使用程序目录下的 `portable-data\settings.json`，目录不可写时保留运行并提示设置保存失败。默认快速保存目录为用户的图片文件夹下的 `ScreenshotTool`。
- [ ] 在 `AtomicFile.cpp` 创建同目录唯一临时文件，调用者写完关闭文件后，通过同卷 rename 发布。`overwrite=false` 时目标重名须失败，`overwrite=true` 时才允许替换。失败或放弃时析构清理临时文件。
- [ ] 在 `Main.cpp` 和 `TrayApp.cpp` 建立 STA UI、会话内命名互斥、隐藏的顶层消息窗口、托盘图标和 `TaskbarCreated` 恢复。设置窗口使用 Win32 原生控件，支持更改快捷键和保存目录。改键顺序为注册备用 ID、持久化新设置、注销旧 ID。注册或持久化失败时保留旧设置，初次注册失败时托盘项仍可进入设置。
- [ ] 获得测试批准后运行 `SettingsDefaults`、`SettingsRoundTrip`。手工启动和退出程序，验证第二次启动、托盘图标恢复、同一快捷键冲突和改键持久化。此任务交付可独立运行的托盘，截图入口在任务 3 接通。

## 任务 2 · 多屏几何和 WGC 取帧

**文件** `src/core/Geometry.h/.cpp`、`src/capture/DesktopTopology.h/.cpp`、`src/graphics/GraphicsWorker.h/.cpp`、`src/capture/ScreenCapture.h/.cpp`、`CMakeLists.txt`、`tests/Phase1Tests.cpp`。

**接口** `PointPx` 含有符号 `x/y`，`RectPx` 含有符号 `left/top/right/bottom`。`TilePlacement` 存放源序号、源图像局部矩形和输出图像局部矩形。`MonitorInfo` 包含 `HMONITOR`、物理边界与 DPI，`WindowCandidate` 包含 `HWND`、进程 ID 和可见窗口边界。`CaptureRequest` 按值持有显示器列表或一个 `WindowCandidate`。`CaptureSnapshot` 保存会话编号、桌面边界和按屏划分的自有纹理，帧元数据包含格式、有效区与 QPC 时间戳。指定窗口的 `CaptureSnapshot` 采用窗口画面局部坐标，从 `(0,0)` 开始。

```cpp
RectPx MakeSelection(PointPx anchor, PointPx cursor) noexcept;
std::vector<TilePlacement> PlanTiles(RectPx selection,
                                     std::span<const RectPx> sourceBounds);
DesktopTopology ReadDesktopTopology();
std::optional<WindowCandidate> FindSnapTarget(
    std::span<const WindowCandidate> frontToBack, PointPx point) noexcept;
bool GraphicsWorker::Post(std::function<void(GraphicsDevice&)> job);
using CaptureCompletion = std::function<void(Result<CaptureSnapshot>)>;
void ScreenCapture::TakeSnapshot(uint64_t sessionId, CaptureRequest request,
                                 CaptureCompletion ready);
void ScreenCapture::Cancel(uint64_t sessionId) noexcept;
```

- [ ] 增加 `CrossMonitorCrop`。以左屏 `[-1920,0,0,1080]`、右屏 `[0,200,2560,1640]` 和选区 `[-100,100,100,300]` 为输入，断言输出左屏块 `[0,0,100,200]`、右屏块 `[100,100,200,200]`，其余上方空隙没有源块。另测反向拖动、边缘刚相接和空选区。
- [ ] `DesktopTopology.cpp` 读取每个显示器的物理边界。采集窗口候选时保持前到后顺序，跳过隐藏、最小化、被 DWM 隐藏的窗口及应用自身的工具窗口，优先取 DWM 可见边框。窗口采集开始前重新校验 `HWND` 和进程 ID。
- [ ] `GraphicsWorker.cpp` 使用可停止队列和一个 MTA 线程。只有该线程提交 D3D11 即时上下文操作，首个图形任务才创建带 `D3D11_CREATE_DEVICE_BGRA_SUPPORT` 的设备。检测 device removed 后销毁设备相关资源，下一次使用重新创建。
- [ ] `ScreenCapture.cpp` 使用 `IGraphicsCaptureItemInterop` 和 `Direct3D11CaptureFramePool::CreateFreeThreaded` 按显示器或窗口建会话。回调通过有界通知唤醒图形线程，由图形线程取帧、校验有效尺寸、拷入应用持有纹理后归还帧。所有目标取得首帧后关停会话，再报告成功。首帧超时暂定为 2 秒。取消、目标关闭、设备丢失及超时遵循相同清理路径，清除事件订阅并发送一次完成结果。SDR 使用 BGRA8，HDR 使用 FP16 scRGB，并记录显示器色彩信息。
- [ ] 获得测试批准后运行 `CrossMonitorCrop`。WGC 的实屏取帧、取消后重试和设备重建通过接入任务 3 后的托盘入口验证。此任务独立提供可测的坐标与裁剪模型。

[WGC 桌面互操作](https://learn.microsoft.com/en-us/windows/win32/api/windows.graphics.capture.interop/nn-windows-graphics-capture-interop-igraphicscaptureiteminterop) · [WGC 帧池线程模型](https://learn.microsoft.com/en-us/uwp/api/windows.graphics.capture.direct3d11captureframepool.createfreethreaded)

## 任务 3 · 真正可框选的多屏截图

**文件** `src/app/CaptureSession.h/.cpp`、`src/ui/SelectionOverlay.h/.cpp`、`src/graphics/ImageTypes.h`、`src/graphics/ImageRenderer.h/.cpp`、`src/app/TrayApp.cpp`、`CMakeLists.txt`、`tests/Phase1Tests.cpp`。

**接口** `CaptureCommand` 取 `Region`、`ActiveWindow`、`AllDisplays`。`CpuImage` 为带宽、高、行步长的 BGRA8 sRGB 图像，CPU 导出使用直通 alpha。`ImageSource` 持有 `std::shared_ptr<const CaptureSnapshot>` 或 `std::shared_ptr<const CpuImage>`。`OverlayViewState` 包含只读底图、选区和指针数据，UI 更新后提交给图形线程。

```cpp
void CaptureSession::Start(CaptureCommand command, HWND activeWindow = nullptr);
void CaptureSession::Cancel() noexcept;
void CaptureSession::OnTopologyChanged();
bool CaptureSession::AcceptsResult(uint64_t sessionId) const noexcept;
HRESULT SelectionOverlay::Show(const DesktopTopology& topology);
void SelectionOverlay::Present(OverlayViewState state);
void SelectionOverlay::Close() noexcept;
void ImageRenderer::DrawBase(const ImageSource& source, RectPx crop);
Result<Bgra8> ImageRenderer::ReadPixel(const ImageSource& source, PointPx point);
Result<CpuImage> ImageRenderer::DetachBase(const ImageSource& source, RectPx crop);
```

- [ ] 增加 `StaleCaptureResult`，断言会话 1 取消后，即使其完成回调迟于会话 2 到达，也不能改变后者的选区、底图或忙碌状态。另测重复热键不会启动第二个会话。
- [ ] 接通区域截图热键及托盘的区域、活动窗口、全屏入口。独立活动窗口使用上一个仍有效的外部前台窗口，按非轮询的前台窗口事件缓存。吸附点击采用静态底图上的前景窗口可见像素。状态按待机、待首帧、选择、编辑和输出转换。后台结果带会话编号回到 UI，图形任务以最新状态为准。收到屏幕拓扑变化、超时或设备失效时关闭受影响的会话并显示可重试提示。
- [ ] 在 `SelectionOverlay.cpp` 为每屏创建覆盖窗口及对应合成面。拖动时捕获鼠标，指针用全局物理坐标，工具栏及尺寸提示按对应窗口 DPI 布局。`Esc` 取消，单击采用吸附窗口，拖动生成矩形，确认后可以移动和从边缘调整。放大镜最近邻采样底图，显示原始像素位置与 `#RRGGBB`，按 `C` 复制色值。
- [ ] 在 `ImageRenderer.cpp` 按 `PlanTiles` 合成跨屏区域。将显示器边界平移到以虚拟桌面左上角为原点的底图坐标，再和文档裁剪坐标相交。SDR 在 UINT8 画布上保持 sRGB。HDR 屏以 FP16 scRGB 进入 Direct2D HDR tone map、白位调整与 sRGB 转换链，桌面预览和输出共用映射。透明空隙维持 `A=0`，采集像素按不透明处理，透明像素在 CPU/GPU 边界做直通 alpha 与预乘 alpha 的转换。独立窗口与显示器使用各自的有效尺寸，避免把填充像素或旧帧尺寸当作有效区域。
- [ ] 获得测试批准后运行 `StaleCaptureResult`，并在实屏验证区域、窗口、全屏，100% 和 150% 双屏、负坐标、竖屏、放大镜取色、HDR 色条、`Esc` 取消和拔屏恢复。用已知色块或棋盘格校验屏幕和导出坐标。此任务交付可启动并交互的截图覆盖层。

[Per-Monitor DPI](https://learn.microsoft.com/en-us/windows/desktop/hidpi/high-dpi-desktop-application-development-on-windows) · [Direct2D HDR tone map](https://learn.microsoft.com/en-us/windows/desktop/Direct2D/hdr-tone-map-effect) · [白位调整](https://learn.microsoft.com/windows/win32/direct2d/white-level-adjustment-effect)

## 任务 4 · 标注、撤销与同源预览

**文件** `src/editor/AnnotationDocument.h/.cpp`、`src/ui/AnnotationToolbar.h/.cpp`、`src/app/CaptureSession.h/.cpp`、`src/graphics/ImageRenderer.h/.cpp`、`CMakeLists.txt`、`tests/Phase1Tests.cpp`。

**接口** `AnnotationId` 为 `uint64_t`。`Annotation` 保存 ID、颜色、笔宽以及矩形、椭圆、箭头、路径、文字、序号、马赛克之一的几何数据，荧光笔为有透明度的路径。`DocumentView` 持有不可变底图、局部裁剪矩形与当前标注集合。标注和裁剪以底图为原点描述，裁剪变化不修改已有标注坐标。`EditorAction` 对应工具选择、复制、保存、快速保存、贴图、撤销及重做。

```cpp
AnnotationDocument::AnnotationDocument(ImageSource source, RectPx crop);
AnnotationId AnnotationDocument::Add(Annotation annotation);
bool AnnotationDocument::Replace(AnnotationId id, Annotation annotation);
bool AnnotationDocument::Remove(AnnotationId id);
bool AnnotationDocument::SetCrop(RectPx crop);
bool AnnotationDocument::Undo();
bool AnnotationDocument::Redo();
DocumentView AnnotationDocument::Freeze() const;
Result<CpuImage> ImageRenderer::RenderSdr(const DocumentView& view);
```

- [ ] 增加 `AnnotationHistory`。依次增加箭头、文字、改变选区，验证一次撤销仅恢复裁剪，二次撤销移除文字，重做恢复同一 ID。撤销后新操作丢弃重做分支。`Freeze` 返回的旧快照不受后续编辑影响。
- [ ] 在 `AnnotationDocument.cpp` 保存底图引用和标注操作历史。一次鼠标拖动、一次文字提交或一次选区调整各产生一个历史项，历史上限暂定为 100 次。编号从 1 开始，新增时分配，撤销重做恢复原编号。支持选中标注后移动或删除。
- [ ] 在 `AnnotationToolbar.cpp` 实现选区旁的新工具栏与原生文字输入控件。绘制时显示未提交的临时图形，`Esc` 先取消当前输入，`Ctrl+Z` 撤销、`Ctrl+Y` 重做。进入文字输入后保留原生输入法、选择及复制操作，截图快捷操作在文本提交后恢复。
- [ ] 由 `ImageRenderer` 支持同一组绘制操作用于现场预览与输出。笔宽按图像像素，预览仅变换查看比例。马赛克先按遮盖矩形采样底图再叠加效果，PNG/JPEG 和复制结果合成所有标注。所有绘制裁剪到当前选区。
- [ ] 获得测试批准后运行 `AnnotationHistory`，并手工验证各工具、中文输入、跨屏工具栏、标注移动删除、撤销重做和裁剪。此任务交付可反复编辑的标注文档。

## 任务 5 · 复制与 PNG/JPEG 保存

**文件** `src/io/ImageExport.h/.cpp`、`src/io/ClipboardImage.h/.cpp`、`src/app/CaptureSession.h/.cpp`、`src/app/TrayApp.cpp`、`CMakeLists.txt`、`tests/Phase1Tests.cpp`。

**接口** `ImageFormat` 取 `Png`、`Jpeg`，`ClipboardPayload` 持有用于发布的 PNG 和 `CF_DIBV5` 字节。`ClipboardInput` 持有读取后独立保存的 PNG 或 DIB 字节。快速保存按 `Screenshot-yyyyMMdd-HHmmss` 加正确扩展名，冲突时加数字后缀。

```cpp
Result<std::vector<std::byte>> EncodePng(const CpuImage& image);
HRESULT SaveImage(const CpuImage& image, ImageFormat format,
                  const std::filesystem::path& destination, bool overwrite);
std::filesystem::path MakeQuickSavePath(const std::filesystem::path& directory,
                                       ImageFormat format, unsigned suffix);
Result<ClipboardPayload> BuildClipboardPayload(const CpuImage& image);
HRESULT TryWriteClipboard(HWND owner, const ClipboardPayload& payload);
Result<ClipboardInput> CopyClipboardImageData(HWND owner);
Result<CpuImage> DecodeClipboardImage(const ClipboardInput& input);
```

- [ ] 增加 `PngAlphaRoundTrip`、`JpegFlattensAlpha` 和 `ExportKeepsOriginalOnFailure`。用一个透明像素加一个已知不透明色块断言 PNG 原样往返，用白底区像素验证 JPEG 合成允许的编码误差。在临时目录验证禁覆盖冲突和目标占用时原文件字节一致。测试不使用系统剪贴板。
- [ ] 在 `ImageExport.cpp` 用 WIC 编码，保存到 `AtomicFile` 管理的同目录临时文件。`Ctrl+S` 打开另存为，可选 PNG/JPEG，只对用户确认过的同名文件允许覆盖。快速保存按钮将 PNG 保存到设定目录，按原子创建结果处理撞名，禁止覆盖已有图片。保存成功后显示最终路径，失败回到可继续编辑的状态。
- [ ] 在 `ClipboardImage.cpp` 生成注册格式 `PNG` 和标准 `CF_DIBV5`，准备好两份数据后再打开剪贴板。打开被占用时用 UI 定时器按 30 ms 间隔重试，最多 4 次尝试。已成功提交的数据句柄交给系统，未交付句柄由应用释放。至少一个图像格式提交成功才报告复制成功。`CopyClipboardImageData` 在 UI 线程打开剪贴板并在关闭前复制数据。`DecodeClipboardImage` 在 I/O 线程优先解码 PNG，回退时校验 DIB 头、像素偏移和行步长，再交给 WIC。
- [ ] `CaptureSession.cpp` 在图形线程从 `Freeze()` 得到合成图，I/O 线程编码文件或准备剪贴板数据，UI 更新状态。通过会话编号丢弃过期结果，处理错误时保留选区和标注。关闭应用前终止新任务并处理进行中的任务清理。
- [ ] 获得测试批准后运行三个输出用例，并手工验证粘贴到画图和支持 PNG 透明的应用、剪贴板冲突、中文和空格目录、保存取消、快速连存与撤销后导出。此任务交付可保存和分享的完整静态截图流程。

[WIC](https://learn.microsoft.com/en-us/windows/win32/wic/-wic-about-windows-imaging-codec) · [Windows 剪贴板位图格式](https://learn.microsoft.com/en-us/windows/win32/dataxchg/clipboard-formats)

## 任务 6 · 贴图、资源回收与性能验收

**文件** `src/ui/PinWindow.h/.cpp`、`src/app/CaptureMetrics.h/.cpp`、`src/app/TrayApp.h/.cpp`、`src/app/CaptureSession.h/.cpp`、`src/graphics/ImageRenderer.h/.cpp`、`CMakeLists.txt`、`tests/Phase1Tests.cpp`。

**接口** `PinAsset` 含独立的裁剪后底图和位于该底图局部坐标的标注。贴图窗口由托盘应用持有，应用退出或关闭单个贴图时释放对应实例。`CaptureTiming` 含收到热键、首个有效画面呈现及启用输入的 QPC 时间戳。

```cpp
Result<PinAsset> MakePinAsset(ImageRenderer& renderer, const DocumentView& view);
HRESULT PinWindow::Show(PinAsset asset, PointPx anchor);
void PinWindow::SetOpacity(float opacity);
void PinWindow::SetZoom(float zoom);
void PinWindow::Close() noexcept;
void CaptureMetrics::Record(CaptureTiming timing);
HRESULT CaptureMetrics::WriteReport(const std::filesystem::path& path) const;
```

- [ ] 增加 `PinCropOwnsOnlySelectedPixels`，从一张 4×4 测试图裁出 `[1,1,3,3]`，断言贴图底图尺寸为 2×2，标注原点相应平移，关闭截图会话后仍可合成。测试 `CaptureP95`，按最近秩取 P95，20 个顺序样本 `1…20 ms` 的结果为 `19 ms`。
- [ ] 在 `PinWindow.cpp` 使用置顶窗口和 DirectComposition 实现显示。初始 100% 比例、100% 不透明度，拖动移动，滚轮缩放范围 10% 至 400%，右键菜单调整透明度 20% 至 100%、继续编辑、复制及关闭。贴图继续编辑复用 `AnnotationToolbar` 和 `AnnotationDocument`。新增托盘“粘贴为贴图”命令，复用剪贴板图像输入。
- [ ] `MakePinAsset` 只读取当前裁剪底图，保留标注对象并迁移坐标。PNG 透明区域保持透明。贴图 GPU 资源由图形线程持有，GPU 重建后用独立 CPU 底图恢复。关闭最后一个贴图且没有截图任务时释放贴图合成资源。
- [ ] 默认不写性能日志。以 `--measure-capture` 启动时记录会话时间和设备环境，结束后写明用户测量文件路径。延迟取热键到输入启用和首帧呈现中较晚的时间点。基准以 Windows 11 x64、集显、1080p 为准，首次采集测试每次重新启动应用并等待托盘就绪，重复 20 次；连续采集在同一进程内连续采样 30 次。空闲工作集在无贴图、无任务时稳定 60 秒后记录。测试样本和结论分别列出，不将其他硬件结果混进基准。
- [ ] 获得测试批准后运行贴图与 P95 用例，手工验证多贴图独立关闭、跨屏缩放、透明度、继续编辑、GPU/显示环境恢复和退出清理。最后执行性能采样及 Windows 10 22H2 兼容验证，报告达标情况及复现条件。此任务交付第一阶段基础版本。

## 拟执行的构建与验收

获得用户对当批测试的确认后，按下列顺序运行。配置成功需生成 `out/build/windows-x64`，构建成功需生成所选配置下的 `ScreenshotTool.exe`，CTest 成功需所有已注册用例通过。新增逻辑用例可在接口接通、函数暂时返回缺省结果时先确认断言失败，再填实现并确认通过。交互和设备事件用实机手工步骤检查。

```powershell
cmake --preset windows-x64
cmake --build --preset windows-x64-debug
ctest --test-dir out/build/windows-x64 -C Debug --output-on-failure
cmake --build --preset windows-x64-release
```

| 批次 | 验收结果 |
| --- | --- |
| 基础启动与配置 | 默认与自定义热键、冲突提示、单实例、托盘重建、设置保存与损坏回退正确。 |
| 像素与交互 | 区域、独立窗口、全屏输出尺寸正确。覆盖层未出现在截图中。负坐标、横竖屏和混合 DPI 像素正确，HDR 输出可读。取消、显示变化和连续触发后可重新截图。 |
| 标注及输出 | 各工具与中文输入正常，撤销重做精确。预览与输出使用同一选区和标注，透明 PNG、白底 JPEG、粘贴及保存重试符合设计。 |
| 贴图及性能 | 多贴图可独立显示、继续编辑和关闭。常驻内存与首帧 P95 按基准记录，Win10 22H2 单独给出通过或失败项。 |

## 实施交接

建议采用单会话顺序实施。采集线程、选区和图像合成需要在同一台 Windows 机器上连贯验证，每完成一组即可看到可运行的能力。也可按任务实施并由独立评审者逐项检查。确认修改范围和实施方式后，从任务 1 开始；执行功能测试前按批次再次确认。
