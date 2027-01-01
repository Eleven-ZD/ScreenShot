#include "capture/ScreenCapture.h"
#include "capture/LiveCapture.h"

#include <dxgi1_6.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

#include <algorithm>
#include <chrono>
#include <mutex>

namespace screenshot {
namespace {

using namespace winrt::Windows::Graphics::Capture;
using namespace winrt::Windows::Graphics::DirectX;
using namespace winrt::Windows::Graphics::DirectX::Direct3D11;
using Clock = std::chrono::steady_clock;

struct DisplayColor {
    bool hdr{};
    float sdrWhiteNits{80.0f};
    HMONITOR monitor{};
};

struct FrameSignal {
    winrt::handle event{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::atomic_bool closed{};
};

struct ActiveCapture {
    ActiveCapture(const GraphicsCaptureItem& item, const IDirect3DDevice& device,
                  RectPx pixels, DisplayColor colorInfo, bool cursor = false,
                  std::function<void()> notify = {}, int32_t bufferCount = 2)
        : bounds(pixels), color(colorInfo), signal(std::make_shared<FrameSignal>()),
          itemRef(item), pool(Direct3D11CaptureFramePool::CreateFreeThreaded(device,
              color.hdr ? DirectXPixelFormat::R16G16B16A16Float : DirectXPixelFormat::B8G8R8A8UIntNormalized,
              bufferCount, item.Size())),
          session(pool.CreateCaptureSession(item)) {
        if (!signal->event) {
            winrt::throw_last_error();
        }
        // WGC callbacks signal readiness; only the graphics worker accesses the D3D context.
        frameToken = pool.FrameArrived(winrt::auto_revoke, [wake = signal, notify](auto&&, auto&&) {
            SetEvent(wake->event.get());
            if (notify) notify();
        });
        closedToken = itemRef.Closed(winrt::auto_revoke, [wake = signal, notify](auto&&, auto&&) {
            wake->closed.store(true, std::memory_order_release);
            SetEvent(wake->event.get());
            if (notify) notify();
        });
        using winrt::Windows::Foundation::Metadata::ApiInformation;
        if (ApiInformation::IsPropertyPresent(L"Windows.Graphics.Capture.GraphicsCaptureSession",
                                               L"IsCursorCaptureEnabled")) {
            session.IsCursorCaptureEnabled(cursor);
        }
        session.StartCapture();
    }

    ~ActiveCapture() {
        frameToken.revoke();
        closedToken.revoke();
        try { session.Close(); } catch (const winrt::hresult_error&) {}
        try { pool.Close(); } catch (const winrt::hresult_error&) {}
    }

    RectPx bounds;
    DisplayColor color;
    std::shared_ptr<FrameSignal> signal;
    GraphicsCaptureItem itemRef;
    Direct3D11CaptureFramePool pool;
    GraphicsCaptureSession session;
    Direct3D11CaptureFramePool::FrameArrived_revoker frameToken;
    GraphicsCaptureItem::Closed_revoker closedToken;
};

float ReadSdrWhite(const wchar_t* displayName) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        UINT pathCount{}, modeCount{};
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) break;
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
        const auto result = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(),
                                               &modeCount, modes.data(), nullptr);
        if (result == ERROR_INSUFFICIENT_BUFFER) continue;
        if (result != ERROR_SUCCESS) break;
        for (const auto& path : std::span(paths).first(pathCount)) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME source{{DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source),
                                                    path.sourceInfo.adapterId, path.sourceInfo.id}};
            if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS ||
                CompareStringOrdinal(source.viewGdiDeviceName, -1, displayName, -1, TRUE) != CSTR_EQUAL) continue;
            DISPLAYCONFIG_SDR_WHITE_LEVEL white{{DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, sizeof(white),
                                                path.targetInfo.adapterId, path.targetInfo.id}};
            if (DisplayConfigGetDeviceInfo(&white.header) == ERROR_SUCCESS && white.SDRWhiteLevel) {
                return static_cast<float>(white.SDRWhiteLevel) * (80.0f / 1000.0f);
            }
        }
        break;
    }
    return 80.0f;
}

DisplayColor ReadDisplayColor(IDXGIFactory2* factory, HMONITOR monitor) {
    if (!monitor) {
        return {};
    }
    for (UINT index = 0; ; ++index) {
        winrt::com_ptr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(index, adapter.put()))) {
            break;
        }
        for (UINT outputIndex = 0; ; ++outputIndex) {
            winrt::com_ptr<IDXGIOutput> output;
            if (FAILED(adapter->EnumOutputs(outputIndex, output.put()))) {
                break;
            }
            if (const auto extended = output.try_as<IDXGIOutput6>()) {
                DXGI_OUTPUT_DESC1 description{};
                if (SUCCEEDED(extended->GetDesc1(&description)) && description.Monitor == monitor) {
                    const bool hdr = description.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                    return {hdr, hdr ? ReadSdrWhite(description.DeviceName) : 80.0f, monitor};
                }
            }
        }
    }
    return {};
}

Result<CapturedTile> ReceiveTile(GraphicsDevice& graphics, ActiveCapture& active,
                                const std::atomic_bool& cancellation, Clock::time_point deadline) {
    while (Clock::now() < deadline && !cancellation.load(std::memory_order_acquire)) {
        if (active.signal->closed.load(std::memory_order_acquire)) {
            return Failure{HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE), L"目标窗口已关闭。"};
        }
        if (const auto frame = active.pool.TryGetNextFrame()) {
            const auto size = frame.ContentSize();
            const auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
            winrt::com_ptr<ID3D11Texture2D> source;
            winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(source.put())));
            D3D11_TEXTURE2D_DESC description{};
            source->GetDesc(&description);
            if (size.Width <= 0 || size.Height <= 0 ||
                size.Width != active.bounds.Width() || size.Height != active.bounds.Height() ||
                static_cast<UINT>(size.Width) > description.Width ||
                static_cast<UINT>(size.Height) > description.Height) {
                frame.Close();
                return Failure{E_FAIL, L"采集目标尺寸已改变，请重新截图。"};
            }
            description.Width = static_cast<UINT>(size.Width);
            description.Height = static_cast<UINT>(size.Height);
            description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            description.Usage = D3D11_USAGE_DEFAULT;
            description.CPUAccessFlags = 0;
            description.MiscFlags = 0;
            winrt::com_ptr<ID3D11Texture2D> owned;
            winrt::check_hresult(graphics.d3d->CreateTexture2D(&description, nullptr, owned.put()));
            const D3D11_BOX region{0, 0, 0, description.Width, description.Height, 1};
            // Keep application-owned pixels before returning the borrowed frame to WGC.
            graphics.immediate->CopySubresourceRegion(owned.get(), 0, 0, 0, 0, source.get(), 0, &region);
            const auto time = frame.SystemRelativeTime().count();
            frame.Close();
            return CapturedTile{active.bounds, std::move(owned), description.Format,
                                active.color.sdrWhiteNits, time, active.color.monitor};
        }
        WaitForSingleObject(active.signal->event.get(), 20);
    }
    if (cancellation.load(std::memory_order_acquire)) {
        return Failure{HRESULT_FROM_WIN32(ERROR_CANCELLED), L"截图已取消。"};
    }
    return Failure{HRESULT_FROM_WIN32(ERROR_TIMEOUT), L"等待屏幕画面超时。"};
}

Result<CaptureSnapshot> Capture(GraphicsDevice& graphics, uint64_t sessionId,
                                const CaptureRequest& request, const std::atomic_bool& cancellation) {
    if (cancellation.load(std::memory_order_acquire)) {
        return Failure{HRESULT_FROM_WIN32(ERROR_CANCELLED), L"截图已取消。"};
    }
    if (!GraphicsCaptureSession::IsSupported()) {
        return Failure{E_NOTIMPL, L"当前系统或显示设备不支持 Windows 图形采集。"};
    }
    graphics.Ensure();
    winrt::com_ptr<::IInspectable> inspectable;
    winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(graphics.d3d.as<IDXGIDevice>().get(),
                                                             inspectable.put()));
    const auto device = inspectable.as<IDirect3DDevice>();
    const auto interop = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
    std::vector<std::unique_ptr<ActiveCapture>> sessions;
    if (request.window) {
        const auto candidate = ReadWindowCandidate(request.window->handle);
        if (!candidate || candidate->process != request.window->process) {
            return Failure{E_INVALIDARG, L"没有可截图的活动窗口。"};
        }
        GraphicsCaptureItem item{nullptr};
        winrt::check_hresult(interop->CreateForWindow(candidate->handle, winrt::guid_of<GraphicsCaptureItem>(),
                                                     winrt::put_abi(item)));
        const auto size = item.Size();
        const auto monitor = MonitorFromWindow(candidate->handle, MONITOR_DEFAULTTONEAREST);
        sessions.push_back(std::make_unique<ActiveCapture>(item, device,
            RectPx{0, 0, size.Width, size.Height}, ReadDisplayColor(graphics.dxgi.get(), monitor)));
    } else {
        for (const auto& monitor : request.monitors) {
            GraphicsCaptureItem item{nullptr};
            winrt::check_hresult(interop->CreateForMonitor(monitor.handle, winrt::guid_of<GraphicsCaptureItem>(),
                                                           winrt::put_abi(item)));
            sessions.push_back(std::make_unique<ActiveCapture>(item, device, monitor.bounds,
                ReadDisplayColor(graphics.dxgi.get(), monitor.handle)));
        }
    }
    if (sessions.empty()) {
        return Failure{E_FAIL, L"找不到可截图的显示器。"};
    }

    CaptureSnapshot snapshot{sessionId, graphics.generation, {}, {}};
    const auto deadline = Clock::now() + std::chrono::seconds(2);
    for (const auto& session : sessions) {
        auto result = ReceiveTile(graphics, *session, cancellation, deadline);
        if (auto* failure = std::get_if<Failure>(&result)) {
            return *failure;
        }
        auto& tile = std::get<CapturedTile>(result);
        snapshot.bounds = Unite(snapshot.bounds, tile.bounds);
        snapshot.tiles.push_back(std::move(tile));
    }
    return snapshot;
}

}

void ScreenCapture::TakeSnapshot(uint64_t sessionId, CaptureRequest request, CaptureCompletion ready) {
    sessionId_ = sessionId;
    cancellation_ = std::make_shared<std::atomic_bool>(false);
    auto completion = std::make_shared<CaptureCompletion>(std::move(ready));
    const bool queued = graphics_.Post([id = sessionId, request = std::move(request), cancel = cancellation_,
                                        completion](GraphicsDevice& graphics) {
        Result<CaptureSnapshot> result = Failure{E_FAIL, L"截图失败。"};
        try {
            result = Capture(graphics, id, request, *cancel);
        } catch (const winrt::hresult_error& error) {
            result = Failure{error.code(), L"无法取得画面。请检查目标窗口或显示器后重试。"};
        } catch (const std::bad_alloc&) {
            result = Failure{E_OUTOFMEMORY, L"没有足够的内存保存画面。"};
        } catch (...) {
            result = Failure{E_FAIL, L"画面采集失败，请重试。"};
        }
        (*completion)(std::move(result));
    });
    if (!queued) {
        (*completion)(Failure{E_ABORT, L"图形线程已退出。"});
    }
}

void ScreenCapture::Cancel(uint64_t sessionId) noexcept {
    if (cancellation_ && sessionId_ == sessionId) {
        cancellation_->store(true, std::memory_order_release);
    }
}


struct LiveCapture::State : std::enable_shared_from_this<State> {
    struct CaptureRegion {
        RectPx bounds;
        int64_t changedAt{};
        uint64_t revision{};
    };

    GraphicsWorker* graphics{};
    uint64_t id{};
    uint64_t generation{};
    LiveCaptureRequest request;
    LiveFrameCallback onFrame;
    LiveCaptureEnd onEnd;
    std::atomic_bool queued{};
    std::atomic_bool stopped{};
    std::unique_ptr<ActiveCapture> active;
    std::mutex regionMutex;
    CaptureRegion region;
    uint64_t publishedRevision{};
    Direct3D11CaptureFrame latestMonitorFrame{nullptr};

    void Finish(HRESULT reason) {
        if (stopped.exchange(true)) return;
        if (latestMonitorFrame) {
            try { latestMonitorFrame.Close(); } catch (const winrt::hresult_error&) {}
            latestMonitorFrame = nullptr;
        }
        active.reset();
        auto completion = std::exchange(onEnd, {});
        onFrame = {};
        if (completion) completion(reason);
    }

    void Schedule() {
        if (stopped.load() || queued.exchange(true)) return;
        const auto self = shared_from_this();
        if (!graphics->Post([self](GraphicsDevice& device) {
                self->queued.store(false);
                self->Frame(device);
            })) queued.store(false);
    }

    void Open(GraphicsDevice& device) {
        try {
            device.Ensure();
            generation = device.generation;
            winrt::com_ptr<::IInspectable> inspectable;
            winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(device.d3d.as<IDXGIDevice>().get(), inspectable.put()));
            const auto runtime = inspectable.as<IDirect3DDevice>();
            const auto interop = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
            GraphicsCaptureItem item{nullptr};
            winrt::check_hresult(interop->CreateForMonitor(request.monitor.handle,
                winrt::guid_of<GraphicsCaptureItem>(), winrt::put_abi(item)));
            active = std::make_unique<ActiveCapture>(item, runtime, request.monitor.bounds,
                ReadDisplayColor(device.dxgi.get(), request.monitor.handle), request.includeCursor,
                [weak = weak_from_this()] { if (const auto state = weak.lock()) state->Schedule(); },
                request.movableRegion ? 3 : 2);
            Schedule();
        } catch (const winrt::hresult_error& error) { Finish(error.code()); }
          catch (...) { Finish(E_FAIL); }
    }

    void Frame(GraphicsDevice& device) {
        if (!active || stopped.load()) return;
        if (device.generation != generation || FAILED(device.d3d->GetDeviceRemovedReason())) {
            Finish(DXGI_ERROR_DEVICE_REMOVED);
            return;
        }
        if (active->signal->closed.load()) {
            Finish(HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE));
            return;
        }
        try {
            auto incoming = active->pool.TryGetNextFrame();
            const bool hasIncoming = static_cast<bool>(incoming);
            if (hasIncoming) {
                if (auto latest = active->pool.TryGetNextFrame()) {
                    incoming.Close();
                    incoming = std::move(latest);
                }
                if (request.movableRegion) {
                    if (latestMonitorFrame) latestMonitorFrame.Close();
                    latestMonitorFrame = std::move(incoming);
                }
            }
            CaptureRegion target;
            {
                const std::scoped_lock lock(regionMutex);
                target = region;
            }
            const bool regionMoved = target.revision != publishedRevision;
            // A move can change the output even when WGC has no new desktop frame.
            const auto frame = request.movableRegion ? latestMonitorFrame : incoming;
            if (!frame || (!hasIncoming && !regionMoved)) return;
            const auto size = frame.ContentSize();
            const auto crop = Offset(target.bounds, -request.monitor.bounds.left, -request.monitor.bounds.top);
            if (size.Width != request.monitor.bounds.Width() || size.Height != request.monitor.bounds.Height() ||
                Intersect(crop, {0, 0, size.Width, size.Height}) != crop) {
                if (!request.movableRegion) frame.Close();
                Finish(E_INVALIDARG);
                return;
            }
            const auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
            winrt::com_ptr<ID3D11Texture2D> source;
            winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(source.put())));
            D3D11_TEXTURE2D_DESC desc{};
            source->GetDesc(&desc);
            if (crop.right > static_cast<int>(desc.Width) || crop.bottom > static_cast<int>(desc.Height)) {
                if (!request.movableRegion) frame.Close();
                Finish(E_INVALIDARG);
                return;
            }
            desc.Width = crop.Width();
            desc.Height = crop.Height();
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            desc.MiscFlags = 0;
            desc.CPUAccessFlags = 0;
            desc.Usage = D3D11_USAGE_DEFAULT;
            winrt::com_ptr<ID3D11Texture2D> copy;
            winrt::check_hresult(device.d3d->CreateTexture2D(&desc, nullptr, copy.put()));
            const D3D11_BOX box{static_cast<UINT>(crop.left), static_cast<UINT>(crop.top), 0,
                               static_cast<UINT>(crop.right), static_cast<UINT>(crop.bottom), 1};
            device.immediate->CopySubresourceRegion(copy.get(), 0, 0, 0, 0, source.get(), 0, &box);
            const auto stamp = frame.SystemRelativeTime().count();
            publishedRevision = target.revision;
            if (!request.movableRegion) frame.Close();
            onFrame(device, {id, generation, {{0, 0, crop.Width(), crop.Height()}, std::move(copy), desc.Format,
                                     active->color.sdrWhiteNits, std::max(stamp, target.changedAt), active->color.monitor}, regionMoved});
        } catch (const winrt::hresult_error& error) { Finish(error.code()); }
          catch (...) { Finish(E_FAIL); }
    }
};

LiveCapture::~LiveCapture() {
    if (state_) Stop(state_->id);
}

void LiveCapture::Start(uint64_t id, LiveCaptureRequest request, LiveFrameCallback onFrame, LiveCaptureEnd onEnd) {
    if (state_) Stop(state_->id);
    auto state = std::make_shared<State>();
    state->graphics = &graphics_;
    state->id = id;
    state->request = request;
    state->region.bounds = request.region;
    state->onFrame = std::move(onFrame);
    state->onEnd = std::move(onEnd);
    state_ = state;
    if (!graphics_.Post([state](GraphicsDevice& device) { state->Open(device); })) state->Finish(E_ABORT);
}

void LiveCapture::MoveRegion(uint64_t id, RectPx region, int64_t timestamp) {
    const auto state = state_;
    if (!state || state->id != id || !state->request.movableRegion ||
        region.Width() != state->request.region.Width() || region.Height() != state->request.region.Height() ||
        Intersect(region, state->request.monitor.bounds) != region) return;
    {
        const std::scoped_lock lock(state->regionMutex);
        state->region = {region, timestamp, state->region.revision + 1};
    }
    state->Schedule();
}

void LiveCapture::Stop(uint64_t id) noexcept {
    if (state_ && state_->id == id) {
        auto state = std::move(state_);
        graphics_.Post([state](GraphicsDevice&) { state->Finish(S_OK); });
    }
}

}
