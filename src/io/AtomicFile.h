#pragma once

#include "core/Result.h"

#include <filesystem>

namespace screenshot {

/// Own a sibling temporary file until it has been published or discarded.
class AtomicFile {
public:
    static Result<AtomicFile> Create(const std::filesystem::path& destination);

    AtomicFile(AtomicFile&& other) noexcept;
    AtomicFile& operator=(AtomicFile&&) = delete;
    ~AtomicFile();

    const std::filesystem::path& TempPath() const noexcept;
    /// Rename a closed temporary file to its destination.
    HRESULT Commit(bool overwrite);

private:
    AtomicFile(std::filesystem::path destination, std::filesystem::path temporary);

    std::filesystem::path destination_;
    std::filesystem::path temporary_;
};

}
