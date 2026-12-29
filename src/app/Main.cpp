#include "app/TrayApp.h"

#include <shellapi.h>
#include <winrt/base.h>

#include <string_view>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        int count{};
        const auto arguments = CommandLineToArgvW(GetCommandLineW(), &count);
        bool portable = false;
        bool measure = false;
        for (int index = 1; arguments && index < count; ++index) {
            const std::wstring_view argument(arguments[index]);
            portable |= argument == L"--portable";
            measure |= argument == L"--measure-capture";
        }
        LocalFree(arguments);
        int result{};
        {
            screenshot::TrayApp app;
            result = app.Run(instance, portable, measure);
        }
        winrt::uninit_apartment();
        return result;
    } catch (const winrt::hresult_error& error) {
        MessageBoxW(nullptr, error.message().c_str(), L"截图工具", MB_ICONERROR);
        return 1;
    } catch (...) {
        MessageBoxW(nullptr, L"应用启动失败。", L"截图工具", MB_ICONERROR);
        return 1;
    }
}
