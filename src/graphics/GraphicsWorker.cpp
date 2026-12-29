#include "graphics/GraphicsWorker.h"

namespace screenshot {

void GraphicsDevice::Ensure() {
    if (d3d && SUCCEEDED(d3d->GetDeviceRemovedReason())) {
        return;
    }
    Reset();

    GraphicsDevice next;
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    winrt::check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        nullptr, 0, D3D11_SDK_VERSION, next.d3d.put(), nullptr, next.immediate.put()));
    const auto dxgiDevice = next.d3d.as<IDXGIDevice>();
    winrt::com_ptr<IDXGIAdapter> adapter;
    winrt::check_hresult(dxgiDevice->GetAdapter(adapter.put()));
    winrt::check_hresult(adapter->GetParent(IID_PPV_ARGS(next.dxgi.put())));

    winrt::com_ptr<ID2D1Factory1> factory;
    winrt::check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.put()));
    winrt::com_ptr<ID2D1Device> drawingDevice;
    winrt::check_hresult(factory->CreateDevice(dxgiDevice.get(), drawingDevice.put()));
    winrt::check_hresult(drawingDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, next.d2d.put()));
    next.d2d->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
    winrt::check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(next.text.put())));
    winrt::check_hresult(DCompositionCreateDevice(dxgiDevice.get(), IID_PPV_ARGS(next.composition.put())));
    next.generation = generation + 1;
    *this = std::move(next);
}

void GraphicsDevice::Reset() noexcept {
    if (d2d) {
        d2d->SetTarget(nullptr);
    }
    composition = nullptr;
    text = nullptr;
    d2d = nullptr;
    dxgi = nullptr;
    immediate = nullptr;
    d3d = nullptr;
}

GraphicsWorker::~GraphicsWorker() {
    Stop();
}

bool GraphicsWorker::Post(std::function<void(GraphicsDevice&)> job) {
    const std::scoped_lock lock(mutex_);
    if (stopping_) {
        return false;
    }
    if (!thread_.joinable()) {
        thread_ = std::thread([this] { Run(); });
    }
    jobs_.push_back(std::move(job));
    ready_.notify_one();
    return true;
}

void GraphicsWorker::Stop() {
    {
        const std::scoped_lock lock(mutex_);
        stopping_ = true;
        ready_.notify_one();
    }
    if (thread_.joinable()) {
        thread_.join();
    }
}

void GraphicsWorker::Run() {
    winrt::init_apartment();
    {
        GraphicsDevice device;
        std::unique_lock lock(mutex_);
        for (;;) {
            ready_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
            if (jobs_.empty()) {
                break;
            }
            auto job = std::move(jobs_.front());
            jobs_.pop_front();
            lock.unlock();
            try {
                job(device);
            } catch (...) {
                // A job reports its own failures to the UI.
            }
            lock.lock();
        }
    }
    winrt::uninit_apartment();
}

}
