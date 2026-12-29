#pragma once

#include <d2d1_3.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_3.h>
#include <winrt/base.h>

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace screenshot {

/// Graphics resources are created, used, and rebuilt on the graphics thread.
struct GraphicsDevice {
    winrt::com_ptr<ID3D11Device> d3d;
    winrt::com_ptr<ID3D11DeviceContext> immediate;
    winrt::com_ptr<IDXGIFactory2> dxgi;
    winrt::com_ptr<ID2D1DeviceContext> d2d;
    winrt::com_ptr<IDWriteFactory> text;
    winrt::com_ptr<IDCompositionDevice> composition;
    uint64_t generation{};

    /// Lazily recreate the device after a device-removed error.
    void Ensure();
    void Reset() noexcept;
};

class GraphicsWorker {
public:
    ~GraphicsWorker();
    /// Queue graphics work without blocking the UI thread.
    bool Post(std::function<void(GraphicsDevice&)> job);
    /// Drain queued resource cleanup and join the worker.
    void Stop();

private:
    void Run();

    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::function<void(GraphicsDevice&)>> jobs_;
    std::thread thread_;
    bool stopping_{};
};

}
