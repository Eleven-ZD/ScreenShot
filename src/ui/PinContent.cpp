#include "ui/PinContent.h"

#include <algorithm>
#include <cstring>
#include <cwctype>
#include <cwchar>
#include <regex>

namespace screenshot {
namespace {

int Hex(wchar_t c) {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}

void Paint(CpuImage& image, RectPx area, Bgra8 color) {
    for (int y = area.top; y < area.bottom; ++y) {
        auto* row = image.bytes.data() + y * image.stride;
        for (int x = area.left; x < area.right; ++x) std::memcpy(row + x * 4, &color, sizeof(color));
    }
}

}

std::optional<Bgra8> ParsePinColor(std::wstring_view text) {
    while (!text.empty() && iswspace(text.front())) text.remove_prefix(1);
    while (!text.empty() && iswspace(text.back())) text.remove_suffix(1);
    int r{}, g{}, b{};
    if ((text.size() == 4 || text.size() == 7) && text.front() == L'#') {
        for (const auto c : text.substr(1)) if (Hex(c) < 0) return {};
        if (text.size() == 4) {
            r = Hex(text[1]) * 17; g = Hex(text[2]) * 17; b = Hex(text[3]) * 17;
        } else {
            r = Hex(text[1]) * 16 + Hex(text[2]);
            g = Hex(text[3]) * 16 + Hex(text[4]);
            b = Hex(text[5]) * 16 + Hex(text[6]);
        }
    } else {
        if (text.size() > 40 || !text.starts_with(L"rgb")) return {};
        static const std::wregex pattern(LR"(rgb\(\s*([0-9]{1,3})\s*,\s*([0-9]{1,3})\s*,\s*([0-9]{1,3})\s*\))");
        std::match_results<std::wstring_view::const_iterator> match;
        if (!std::regex_match(text.begin(), text.end(), match, pattern)) return {};
        r = std::stoi(match[1].str()); g = std::stoi(match[2].str()); b = std::stoi(match[3].str());
        if (r > 255 || g > 255 || b > 255) return {};
    }
    return Bgra8{static_cast<uint8_t>(b), static_cast<uint8_t>(g), static_cast<uint8_t>(r), 255};
}

Result<PinAsset> BuildTextOrColorPin(ImageRenderer& renderer, std::wstring_view text) {
    if (text.empty() || text.size() > 8192) return Failure{E_INVALIDARG, L"贴图文字为空或太长。"};
    const auto color = ParsePinColor(text);
    const int width = color ? 250 : 520;
    const int lines = 1 + static_cast<int>(std::ranges::count(text, L'\n')) +
                      static_cast<int>(text.size() / 26);
    const int height = color ? 88 : std::max(70, lines * 23 + 32);
    auto image = CpuImage::Allocate(width, height);
    if (!image.Valid()) return Failure{E_INVALIDARG, L"文字贴图超出图像尺寸上限。"};
    Paint(image, {0, 0, width, height}, {47, 34, 26, 255});
    auto word = std::make_shared<Annotation>();
    word->tool = AnnotationTool::Text;
    word->width = 3;
    word->points = {{16, 14}, {width - 16, height - 12}};
    word->color = {248, 248, 248, 255};
    word->text = text;
    if (color) {
        Paint(image, {16, 16, 84, 72}, *color);
        wchar_t hex[8]{};
        swprintf_s(hex, L"#%02X%02X%02X", color->red, color->green, color->blue);
        word->text = hex;
        word->points = {{102, 30}, {width - 12, 71}};
    }
    const auto base = std::make_shared<const CpuImage>(std::move(image));
    auto rendered = renderer.RenderSdr({base, ImageBounds(base), {word}, {}});
    if (const auto* failure = std::get_if<Failure>(&rendered)) return *failure;
    return PinAsset{std::make_shared<const CpuImage>(std::get<CpuImage>(std::move(rendered))), {}, {}};
}

PointPx RotatedPinExtent(PointPx extent, int quarterTurns) noexcept {
    return quarterTurns % 2 == 0 ? extent : PointPx{extent.y, extent.x};
}

CpuImage RotatePinImage(const CpuImage& source, int quarterTurns) {
    const int turns = (quarterTurns % 4 + 4) % 4;
    if (!turns) return source;
    const auto size = RotatedPinExtent({source.width, source.height}, turns);
    auto result = CpuImage::Allocate(size.x, size.y);
    if (!source.Valid() || !result.Valid()) return {};
    for (int y = 0; y < source.height; ++y) {
        for (int x = 0; x < source.width; ++x) {
            const auto point = turns == 1 ? PointPx{source.height - 1 - y, x} :
                turns == 2 ? PointPx{source.width - 1 - x, source.height - 1 - y} :
                             PointPx{y, source.width - 1 - x};
            std::memcpy(result.bytes.data() + point.y * result.stride + point.x * 4,
                source.bytes.data() + y * source.stride + x * 4, 4);
        }
    }
    return result;
}

D2D1_MATRIX_3X2_F PinRotation(RectPx bounds, int quarterTurns) noexcept {
    switch ((quarterTurns % 4 + 4) % 4) {
    case 1: return D2D1::Matrix3x2F(0, 1, -1, 0, static_cast<float>(bounds.Height()), 0);
    case 2: return D2D1::Matrix3x2F(-1, 0, 0, -1, static_cast<float>(bounds.Width()), static_cast<float>(bounds.Height()));
    case 3: return D2D1::Matrix3x2F(0, -1, 1, 0, 0, static_cast<float>(bounds.Width()));
    default: return D2D1::Matrix3x2F::Identity();
    }
}

}
