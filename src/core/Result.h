#pragma once

#include <windows.h>

#include <string>
#include <variant>

namespace screenshot {

struct Failure {
    HRESULT code;
    std::wstring message;
};

template<class T>
using Result = std::variant<T, Failure>;

inline HRESULT LastErrorResult() noexcept {
    const auto error = GetLastError();
    return error == ERROR_SUCCESS ? E_FAIL : HRESULT_FROM_WIN32(error);
}

}
