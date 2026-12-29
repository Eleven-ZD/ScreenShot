#include "io/AtomicFile.h"

#include <objbase.h>

#include <utility>

namespace screenshot {

AtomicFile::AtomicFile(std::filesystem::path destination, std::filesystem::path temporary)
    : destination_(std::move(destination)), temporary_(std::move(temporary)) {}

AtomicFile::AtomicFile(AtomicFile&& other) noexcept
    : destination_(std::move(other.destination_)), temporary_(std::exchange(other.temporary_, {})) {}

AtomicFile::~AtomicFile() {
    if (!temporary_.empty()) {
        DeleteFileW(temporary_.c_str());
    }
}

Result<AtomicFile> AtomicFile::Create(const std::filesystem::path& destination) {
    GUID id{};
    if (const HRESULT result = CoCreateGuid(&id); FAILED(result)) {
        return Failure{result, L"无法生成临时文件名。"};
    }
    wchar_t name[40]{};
    StringFromGUID2(id, name, static_cast<int>(std::size(name)));
    const auto temporary = destination.parent_path() / (std::wstring(L".screenshot-") + name + L".tmp");
    const HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return Failure{LastErrorResult(), L"无法在目标目录创建临时文件。"};
    }
    CloseHandle(file);
    return AtomicFile(destination, temporary);
}

const std::filesystem::path& AtomicFile::TempPath() const noexcept {
    return temporary_;
}

HRESULT AtomicFile::Commit(bool overwrite) {
    if (temporary_.empty()) {
        return E_UNEXPECTED;
    }
    const DWORD flags = MOVEFILE_WRITE_THROUGH | (overwrite ? MOVEFILE_REPLACE_EXISTING : 0);
    if (!MoveFileExW(temporary_.c_str(), destination_.c_str(), flags)) {
        return LastErrorResult();
    }
    temporary_.clear();
    return S_OK;
}

}
