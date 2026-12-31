# Windows 截图工具第二阶段 Implementation Plan

> **实施方式** 方案获批后继续在当前会话按任务实施，按 superpowers:executing-plans 跟进。各任务能独立编译，算法与文件输出用合成输入验证。

**目标** 完成控件吸附、自由形状和多窗口截图、增强贴图、离线中英文 OCR、二维码、长截图，以及区域录屏和 MP4/GIF/WebP 输出。

**架构** 继续使用第一阶段的 Win32、WGC、D3D11 和标注文档。新增选区蒙版统一预览、文件、剪贴板与贴图中的像素范围。长截图和录屏共享连续采集源，分别处理帧匹配和音视频编码。

**设计依据** [已批准的总体架构](../specs/2026-12-29-windows-screenshot-design.md) · [第一阶段方案](./2026-12-29-windows-screenshot-phase-1.md)

## 全局约束

- 保持普通用户、单进程和离线运行。Windows 11 x64 为主验收平台，Windows 10 22H2 x64 为兼容目标。
- 保留既有托盘、热键、矩形截图、标注、PNG/JPEG 和基础贴图入口。静态截图仍然只取首帧，连续采集仅在长截图或录屏时启动。
- 第一阶段的 10 项自动用例保留为回归用例。第二阶段加入不依赖真实桌面、麦克风或系统剪贴板的自动用例，执行前另行确认。跳过桌面交互测试。
- 源码修改方案经确认后实施。自定义接口使用简短职责注释，线程、坐标、所有权或清理顺序写明约束。Git 提交需要另行许可。
- 完整版构建固定 vcpkg 基线 9eec002df1cd109f8f104cd966a763daf9751489，使用 x64-windows-static。OCR 资源使用 tessdata_fast 4.1.0 的 eng 和 chi_sim，随完整发行包一起部署，程序按需从本地加载。基础 Windows 构建预设仍可独立使用，完整发行包由 windows-x64-full 预设生成。 [vcpkg 固定基线](https://github.com/microsoft/vcpkg/commit/9eec002df1cd109f8f104cd966a763daf9751489) · [vcpkg 清单](https://learn.microsoft.com/vcpkg/reference/vcpkg-json) · [OCR 语言包](https://github.com/tesseract-ocr/tessdata_fast/tree/4.1.0)

## 评审重点

1. 异形选区之外的图像和标注必须保持透明，覆盖 MaskRebase 和 SelectionPathEvenOdd。
2. 控件或识别结果迟到时，不能覆盖正在拖动的新选区或打开过期面板，覆盖 ElementHitStale 和 RecognitionCancelled。
3. 连续帧的生产速度超过消费速度时仍保持队列有界，取消后恢复原选区，覆盖 LiveQueueBackpressure 和 LiveModeCancelRestoresDocument。
4. 重复内容、固定页眉和缓存写入失败时，长截图应保留最近确认的拼接结果，覆盖 ScrollRepeatedPattern、ScrollFixedHeader 和 ScrollPartialFailure。
5. 编码停止、导出取消和文件同名失败时，应收尾已有媒体并保留目标文件，覆盖 RecorderStopFinalize、VideoExportCancellation 和第一阶段 ExportKeepsOriginalOnFailure。

## 现有代码修改位置

行号以当前第一阶段源码为基准。多个任务共有一个位置时，按任务顺序在同一入口接入，修改时用函数名定位。每个新增文件的范围都是第 1 行至 EOF。

| 任务 | 现有文件位置 | 修改内容 |
| --- | --- | --- |
| 1–6 | CMakeLists.txt 8–35、37–45、47–58 | 追加模块、系统链接库、可选完整构建依赖、版本信息和自动用例注册 |
| 3、6 | CMakePresets.json 1–23 | 新增 windows-x64-full 配置和 Release 构建预设，依赖工具链指向已定位的 vcpkg |
| 1–6 | src/app/CaptureSession.h 11–97 | 会话公开入口和私有成员，增加选区控制、识别任务与连续模式 |
| 1、2、4 | src/app/CaptureSession.cpp 170–198、200–244、246–282、307–342 | 构造与析构、选区起点、异步回调校验、取消及拓扑变化 |
| 1、3–6 | src/app/CaptureSession.cpp 344–372、374–427、429–464、466–491、493–536、538–608 | 模式输入分发、蒙版提交、工具栏入口和连续模式返回结果 |
| 1–3 | src/app/CaptureSession.cpp 629–735、775–784、786–817、819–847 | 输出蒙版和贴图方向、恢复贴图、贴图 OCR 和剪贴板文本分派 |
| 2、4–6 | src/app/TrayApp.h 17–58；src/app/TrayApp.cpp 16–35、60–116、159–177、230–268、297–358 | 托盘增加恢复贴图、退出穿透及停止录制，关闭时取消并收尾连续模式 |
| 1 | src/ui/SelectionOverlay.h 7–58；src/ui/SelectionOverlay.cpp 18–35、148–255、286–336 | 显示选区模式、异形蒙版、控件候选和多窗口选择，输入分发保持现有焦点方式 |
| 1、3、5、6 | src/ui/AnnotationToolbar.h 7–38；src/ui/AnnotationToolbar.cpp 16–32、51–120、161–176 | 加入截图模式提示、识别和连续采集按钮，工具栏按可用宽度重排 |
| 1 | src/editor/AnnotationDocument.h 28–61；src/editor/AnnotationDocument.cpp 31–32、67–76、94–106 | 为文档及历史加入不可变蒙版；裁剪和撤销保持原图坐标 |
| 1、2、4、6 | src/graphics/ImageRenderer.h 25–51；src/graphics/ImageRenderer.cpp 174–240、356–368、370–450 | 共用蒙版、贴图文本和流式采集裁剪。导出区分原图像素与已合成标注的像素 |
| 1–3 | src/ui/PinWindow.h 8–54；src/ui/PinWindow.cpp 19–32、35–59、66–141、143–202、204–281 | 保留选区蒙版与贴图旋转状态，增加穿透和编辑／识别菜单 |
| 2 | src/io/ClipboardImage.h 7–22；src/io/ClipboardImage.cpp 182–207 | 读取剪贴板贴图内容，保留原图优先级，加上受限长度的 Unicode 文本 |
| 4 | src/capture/ScreenCapture.h 11–47；src/capture/ScreenCapture.cpp 21–99、101–198、200–227 | 抽出窗口／显示器的原生 WGC 创建逻辑，静态与连续路径复用设备、帧池和帧元数据 |
| 5 | src/io/ImageExport.h 10–20；src/io/ImageExport.cpp 22–68、131–150 | WIC 新增逐行 PNG 编码入口，复用同目录临时文件与发布规则 |
| 1、4 | tests/Phase1Tests.cpp 68–86、155–165 | 扩展现有坐标、会话号和贴图用例，其余第一阶段测试保持原断言 |

## 任务 1 · 自由选区、多窗口选区与控件吸附

**新增文件** src/editor/SelectionMask.h、src/editor/SelectionMask.cpp、src/editor/SelectionInteraction.h、src/editor/SelectionInteraction.cpp、src/capture/ElementHitTest.h、src/capture/ElementHitTest.cpp、tests/Phase2SelectionTests.cpp。每个文件从第 1 行至 EOF。

**接口** SelectionMode 取 Rectangle、Freeform、MultiWindow。SelectionMask 由源图像坐标的闭合路径或窗口矩形并集构造。DocumentView 以可空共享引用携带蒙版。

~~~
Result<SelectionMask> SelectionMask::FromPath(std::vector<PointPx> points, RectPx imageBounds)
SelectionMask SelectionMask::FromWindows(std::span<const RectPx> windows, RectPx imageBounds)
bool SelectionMask::Contains(PointPx point) const noexcept
SelectionMask SelectionMask::Rebase(PointPx origin) const
void ElementHitTest::Request(ElementHitRequest request, ElementHitCompletion completion)
bool AcceptElementHit(const ElementHitRequest& active, const ElementHitResult& result) noexcept
Result<CpuImage> ImageRenderer::RenderDocument(const DocumentView& view, RenderContent content)
~~~

- [ ] 扩展选区输入。Tab 在矩形、自由、多个窗口模式之间切换，覆盖层显示当前模式。自由模式拖动形成闭合路径，逐点点击形成多边形，Enter 提交，Esc 取消。多窗口模式点击切换各窗口，将重叠窗口并集作为结果。选区面积为空时留在选区界面。矩形模式沿用原拖动和吸附。
- [ ] 自由路径用奇偶填充，窗口集合用区域并集。路径及窗口边界均裁到源图像范围。ImageRenderer 用同一个几何蒙版约束底图和标注，蒙版之外的 PNG 与复制位图像素保持透明，JPEG 仍按白底展平。进入贴图时将蒙版平移到裁剪后图像原点。
- [ ] 使用 UI Automation 在独立 MTA worker 从目标 HWND 的子树查找包含指针的可见控件，边界限制在目标窗口内。每个请求附会话号、递增请求号、目标窗口与物理光标位置。限频并覆盖尚未开始的旧请求，设置 provider 连接和事务等待时间。拖动、超时、窗口失效或响应过期时立即沿用窗口级候选，UI 线程只接收结果。 [UI Automation 事务超时](https://learn.microsoft.com/en-us/windows/win32/api/uiautomationclient/nf-uiautomationclient-iuiautomation2-put_transactiontimeout)
- [ ] 确认测试范围后验证 SelectionMaskUnion（两个相交窗只覆盖并集）、SelectionPathEvenOdd（自交区域奇偶规则及外部透明）、MaskRebase（负坐标副屏裁剪到图像原点）、ElementHitStale（旧会话、旧指针和拖动时的检测结果不得替换选区）。用小型像素夹具验证蒙版之外无标注泄漏。

## 任务 2 · 文本和颜色贴图、旋转、穿透与恢复

**新增文件** src/ui/PinContent.h、src/ui/PinContent.cpp、src/ui/PinHistory.h、src/ui/PinHistory.cpp、tests/Phase2PinTests.cpp。每个文件从第 1 行至 EOF。

**接口** ClipboardPinInput 为图像字节或 Unicode 文本。PinViewState 保存位置、缩放、不透明度、顺时针四分之一圈数和鼠标穿透标志。ClosedPin 携带独立 PinAsset 和 PinViewState。

~~~
Result<ClipboardPinInput> CopyClipboardPinInput(HWND owner)
Result<PinAsset> BuildTextOrColorPin(ImageRenderer& renderer, std::wstring_view text)
PinViewState PinWindow::ViewState() const noexcept
HRESULT PinWindow::SetPassthrough(bool enabled)
void PinWindow::RotateBy(int quarterTurns)
void PinHistory::Remember(ClosedPin pin)
const ClosedPin* PinHistory::Newest() const noexcept
void PinHistory::PopNewest()
~~~

- [ ] 读取时先使用可解码图片，纯文本调用 DirectWrite 做原生文本贴图。完整匹配 #RGB、#RRGGBB 或 rgb(r,g,b) 时显示色块和规范化色值。读剪贴板时只复制所需内容，再在工作线程解码或栅格化。
- [ ] 贴图菜单新增顺、逆时针 90°、鼠标穿透。旋转影响显示和复制结果，继续编辑沿用原图坐标，应用编辑后恢复原来的旋转状态。普通贴图继续用 DComp，穿透时由 WS_EX_LAYERED / WS_EX_TRANSPARENT 的呈现窗口消费已渲染像素。成功创建穿透窗口后才隐藏普通贴图；恢复由托盘“退出贴图穿透”触发。 [Win32 分层窗口的命中规则](https://learn.microsoft.com/en-us/windows/win32/winmsg/window-features)
- [ ] 手动关闭的贴图放进本次进程的恢复栈，最多 10 项并按像素预算回收最旧项。托盘“恢复最近贴图”只在新窗口成功显示后移出记录，显示器变化时将恢复位置限制在当前可见工作区。
- [ ] 确认后验证 PinClipboardTypes（图片优先、合法颜色与普通文本分流）、PinQuarterTurn（非对称像素旋转方向正确）、PinRestoreOrder（后关先恢复和恢复失败保留）、PinHistoryBudget（重复记录与淘汰的资源上限）。

## 任务 3 · 离线 OCR 与二维码

**新增文件** vcpkg.json、cmake/Phase2Dependencies.cmake、src/recognition/RecognitionService.h、src/recognition/RecognitionService.cpp、src/ui/RecognitionWindow.h、src/ui/RecognitionWindow.cpp、tests/Phase2RecognitionTests.cpp。每个文件从第 1 行至 EOF。语言包和许可证通过配置复制到完整发行目录的 tessdata；测试夹具在测试中生成。

**接口** RecognitionRequest 携带会话号、请求号、识别类型和独立原始选区图像。RecognitionResult 返回有序文本、文本框和置信度或二维码内容及角点，坐标还原到原图。

~~~
void RecognitionService::Start(RecognitionRequest request, RecognitionCompletion completion)
void RecognitionService::Cancel(uint64_t sessionId) noexcept
void RecognitionWindow::Show(const RecognitionResult& result)
~~~

- [ ] 完整构建通过 CMake 链接 Tesseract 和 ZXing-C++；OCR 用本地 eng+chi_sim 语言模型，二维码扫描限定 QR 格式。配置时检查语言包，识别模块在用户首次请求时才初始化。保存路径通过可执行文件位置解析，便携包启用后仍能从 Unicode 路径打开模型。缺少模型的错误只返回给识别面板。 [Tesseract](https://github.com/tesseract-ocr/tesseract) · [ZXing-C++](https://github.com/zxing-cpp/zxing-cpp)
- [ ] 截图工具栏与图片贴图菜单加入“文字识别”和“二维码”。调用任务 1 的 OriginalOnly 渲染，将蒙版之外透明像素转成白底输入，标注保持在原编辑器。单个识别 worker 执行任务，取消通过请求标志和 Tesseract 进度接口传播，晚到结果由会话号过滤。结果面板支持选择文字、复制文本和查看二维码内容，链接由用户决定后续操作。
- [ ] 确认后验证 OcrFixture（合成中英文结果和框位置）、OcrMissingData（缺模型返回错误，调用方仍能处理图片）、RecognitionCancelled（过期结果不打开面板）、QrRoundTrip（合成二维码含中文内容可读，非二维码输入返回明确空结果）。

## 任务 4 · 连续取帧、控件遮挡处理和统一生命周期

**新增文件** src/capture/LiveCapture.h、src/capture/LiveCapture.cpp、src/app/LiveCaptureSession.h、src/app/LiveCaptureSession.cpp、src/ui/LiveCaptureControls.h、src/ui/LiveCaptureControls.cpp、tests/Phase2LiveCaptureTests.cpp。每个文件从第 1 行至 EOF。

**接口** LiveCaptureRequest 描述一个显示器和该屏幕内的物理像素矩形。LiveFrame 携带已裁剪的应用自有纹理、设备代次、色彩信息与从 WGC 读出的 100 ns 时间戳。LiveFrameCallback 在图形线程收到帧，接收方通过有界交接将编码或拼接任务移交后台。

~~~
void LiveCapture::Start(uint64_t id, LiveCaptureRequest request,
                        LiveFrameCallback onFrame, LiveCaptureEnd onEnd)
void LiveCapture::Stop(uint64_t id) noexcept
Result<LiveCaptureRequest> MakeLiveRequest(const DesktopTopology& desktop, RectPx screenRegion,
                                           const SelectionMask* mask)
void LiveCaptureSession::Start(LiveMode mode, LiveCaptureRequest request)
void LiveCaptureSession::Cancel() noexcept
~~~

- [ ] 抽出 ScreenCapture 现有采集项、帧池、帧资源及设备代次检查，原静态截图继续复用这套代码。连续模式用 FrameArrived 发出可合并的通知，图形线程在短任务里取帧、裁剪并及时归还 WGC 帧。同一流最多保留一个待处理的取帧通知，消费端慢时丢旧帧。使用会话号检测迟到回调，结束事件仅通知一次。 [WGC 帧与时钟](https://learn.microsoft.com/en-us/windows/apps/develop/media-authoring-processing/screen-capture)
- [ ] 长截图和录屏使用单显示器内的矩形。矩形超出显示器或来自异形选区时保留编辑状态并提示重选。进入连续模式后先隐藏静态覆盖层；独立控制条使用 WDA_EXCLUDEFROMCAPTURE 排除自家窗口。排除设置失败时把控制条移到采集区外或用托盘操作。窗口显示实际运行状态，系统捕获指示保留。 [录制控制窗口排除](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setwindowdisplayaffinity)
- [ ] 在 CaptureSession 增加连续模式的独占状态，保留进模式前的标注文档供取消后恢复。目标关闭、屏幕重排、设备失效、用户停止和应用退出汇入同一清理路径。UI 回调在清理后收到明确状态；静态截屏或既有贴图可在回到待机后继续使用。
- [ ] 确认后使用模拟帧源验证 LiveRegionValidation（跨屏和异形输入保留原编辑状态）、LiveQueueBackpressure（发布快于消费时容量有上限）、LiveTerminalOnce（关闭与设备失败竞态只完成一次）、LiveModeCancelRestoresDocument（取消恢复原选区与标注）。

## 任务 5 · 长截图、拼接与超长 PNG

**新增文件** src/scroll/ScrollStitcher.h、src/scroll/ScrollStitcher.cpp、src/scroll/ScrollTileStore.h、src/scroll/ScrollTileStore.cpp、src/scroll/ScrollCaptureSession.h、src/scroll/ScrollCaptureSession.cpp、tests/Phase2ScrollTests.cpp。每个文件从第 1 行至 EOF。

**接口** ScrollDirection 为 Vertical 或 Horizontal。StitchResult 区分 Appended、Unchanged、Ambiguous、NoOverlap。ScrollTileStore 保存已确认的像素条带和维度，失败时已提交的条带仍可读取。RowSlice 包含行局部的 x 偏移和连续 BGRA 数据，横向长图按行顺序穿过多个条带。ImageRowReader 签名为 HRESULT(uint32_t firstRow, uint32_t rowCount, std::span<std::byte> output)，输出紧密排列的 BGRA 行。

~~~
StitchResult ScrollStitcher::Push(const CpuImage& viewport)
std::vector<RowSlice> ScrollTileStore::ReadRows(uint32_t first, uint32_t count)
HRESULT SavePngRows(uint32_t width, uint32_t height, ImageRowReader rows,
                    const std::filesystem::path& destination, bool overwrite)
void ScrollCaptureSession::Start(LiveCaptureRequest request, ScrollDirection direction)
void ScrollCaptureSession::SetAutoScroll(bool enabled)
void ScrollCaptureSession::Finish()
~~~

- [ ] 手动纵向和横向采集均沿选定轴比较相邻帧。先用按轴的行／列特征筛选候选偏移，再对重叠区分块做亮度误差比较。忽略不动的边缘条带；完全重复帧记为 Unchanged。重叠不足或两个偏移得分接近时停在最后确认帧并提示往回滚，恢复匹配后继续追加。
- [ ] 自动纵向滚动从用户按下按钮开始，光标在原滚动区域且目标窗口仍有效时才注入滚轮。滚动后等待新帧参与匹配，连续帧无变化、切窗或匹配失败时暂停，用户可切换手动。注入受系统完整性级别限制，失败直接回到手动。 [Win32 SendInput](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-sendinput)
- [ ] 分块保存条带，预览只拼小图。完成后可裁首尾，在普通图像尺寸范围内使用既有编辑器、复制、保存和贴图。超长结果用同目录临时文件和行读取接口直接输出 PNG，内存只保留相邻帧和有界行缓存。拼接或出盘失败时保留已确认部分；取消及成功输出后释放本次临时条带。 [WIC 逐行图像编码](https://learn.microsoft.com/en-us/windows/win32/wic/-wic-creating-encoder)
- [ ] 确认后验证 ScrollVerticalOverlap、ScrollHorizontalOverlap、ScrollRepeatedPattern（拒绝歧义重复）、ScrollFixedHeader（固定头不重复粘贴）、ScrollPartialFailure（写失败保持前缀）和 LongPngRowExport（跨多个条带的首尾裁剪与解码像素正确）。测试使用合成帧和临时目录。

## 任务 6 · 区域录屏、音画同步、回放和动图导出

**新增文件** src/recording/RecordingSession.h、src/recording/RecordingSession.cpp、src/recording/RecordingClock.h、src/recording/RecordingClock.cpp、src/recording/WasapiCapture.h、src/recording/WasapiCapture.cpp、src/recording/Mp4Writer.h、src/recording/Mp4Writer.cpp、src/recording/AnimationExport.h、src/recording/AnimationExport.cpp、src/ui/RecordingPreview.h、src/ui/RecordingPreview.cpp、tests/Phase2RecordingTests.cpp。每个文件从第 1 行至 EOF。

**接口** RecordingOptions 包含单屏矩形、输出大小、默认 30 fps、系统声音和麦克风开关。RecordingArtifact 管理本地临时 MP4 的所有权及预览信息。AnimationOptions 包含目标格式、分辨率与采样帧率。

~~~
MediaTimestamp RecordingClock::VideoAt(uint64_t frameIndex) const noexcept
int64_t RecordingClock::RelativeToStart(int64_t qpc100ns) const noexcept
HRESULT Mp4Writer::Open(const std::filesystem::path& tempFile, const RecordingOptions& options)
HRESULT Mp4Writer::WriteVideo(VideoSample sample)
HRESULT Mp4Writer::WriteAudio(AudioSample sample)
HRESULT Mp4Writer::Finalize()
void RecordingSession::Start(LiveCaptureRequest request, RecordingOptions options)
void RecordingSession::Stop()
HRESULT ExportAnimation(const RecordingArtifact& source, const AnimationOptions& options,
                        const std::filesystem::path& destination, std::stop_token stop)
~~~

- [ ] 用连续采集得到裁剪后的画面，录制默认最大 1920×1080、30 fps，保持选区比例，编码宽高按 NV12 要求对齐到偶数。Media Foundation 使用 H.264/AAC 出 MP4，优先走可用的硬件转换并在开始写帧前验证初始化；软件路径回退使用系统编码器。视频队列取最新可用帧并随时间轴补齐静止画面，限制纹理缓存。录制后端的实际硬件路径在结果中如实记录。 [Media Foundation Sink Writer](https://learn.microsoft.com/en-us/windows/win32/medfound/using-the-sink-writer) · [硬件转换](https://learn.microsoft.com/en-us/windows/win32/medfound/mf-readwrite-enable-hardware-transforms)
- [ ] WASAPI 系统回环与麦克风分别开启，初始关闭。事件驱动取音频，以 GetBuffer 给出的首采样 QPC 时间对齐视频起点，重采样成 48 kHz 并混入同一音轨。空包、正常静音和端点断开分别处理，已启用的音轨间隙按时长填静音。音频和视频统一转为 100 ns 相对时间后写入，确保各轨时间戳单调。恒帧率视频按 floor(frameIndex × 10,000,000 / fps) 算每帧起点，帧长取相邻起点差；音频按累计样本数折算，避免逐帧取整累积漂移。 [WASAPI 时间戳单位](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudiocaptureclient-getbuffer) · [WGC 时间戳](https://learn.microsoft.com/en-us/uwp/api/windows.graphics.capture.direct3d11captureframe.systemrelativetime)
- [ ] 停止时停止输入、收尾队列并 Finalize，只有收尾成功的本地临时文件进入预览。允许暂停回放、选择保存路径与导出格式。最终事务只发布完整文件；导出失败时保留可播放的临时录制以便重试。音视频采集结束后才打开预览窗口。
- [ ] 动图从已完成的 MP4 顺序解码，按选定尺寸和帧率采样，不堆积整段原始帧。GIFLIB 逐帧写入颜色表与帧延时；WebP 使用 libwebp 编码帧并以有界内存写 VP8X/ANIM/ANMF，检查尺寸、时长计数及 RIFF 容器大小后发布文件。用户取消时清理未完成输出并保留本次录制。 [GIFLIB 编码接口](https://giflib.sourceforge.net/gif_lib.html) · [WebP 动画容器](https://developers.google.com/speed/webp/docs/riff_container)
- [ ] 确认后验证 RecordingClockMonotonic、RecordingAudioGap、VideoEvenDimensions、RecorderStopFinalize、Mp4SyntheticRoundTrip（合成视频及 PCM，走软件路径）、AnimationRoundTrip（GIF/WebP 帧数、时长与区分帧）、VideoExportCancellation（取消不替换已有文件）。测试输入来自程序生成数据，避开真实桌面和音频端点。

## 构建和验收顺序

- 先按任务 1–3 交付截图与贴图增强、离线识别，再接通任务 4 的共享采集流。任务 5 和任务 6 都在同一连续采集接口之上独立交付。
- 完整版使用 CMake 配置预设 windows-x64-full 和构建预设 windows-x64-full-release。自动测试获批后，在完整构建目录运行 ctest --test-dir out/build/windows-x64-full -C Release --output-on-failure，覆盖第一阶段回归与第二阶段用例。合格结果为所有获准执行用例通过，输出中列明测试名称和数量。
- 桌面交互测试已跳过，自动用例能证明纯逻辑与合成文件结果。当前环境不能据此确认 Windows 11 的真实录制、热键交互或性能指标。

## 实施记录

Windows x64 Release 基础版与完整版均已编译和链接。完整发行目录包含 ScreenshotTool.exe、tessdata 中的中英文模型、licenses 中的依赖声明，以及两阶段的自动用例程序。本轮按确认范围仅构建，39 项用例已注册，尚未执行。桌面交互、实机录屏和性能指标仍待验证。

Tesseract 5.5.3 通过 cmake/vcpkg-ports/tesseract 的本地构建配置读取随程序部署的模型。录屏预览使用 Windows 默认 MP4 播放器。尚未保存的超长截图排队供托盘依次保存，多份完成的录屏可在预览窗口切换。
