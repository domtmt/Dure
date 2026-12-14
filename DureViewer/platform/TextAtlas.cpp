#include "platform/TextAtlas.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <stdexcept>

namespace dure::viewer {

namespace {

const wchar_t* const kBundledFamily = L"Pretendard";
const wchar_t* const kFallbackFamily = L"Malgun Gothic";
const wchar_t* const kFontFiles[] = { L"Pretendard-Regular.ttf", L"Pretendard-SemiBold.ttf" };

// 글꼴 폴더를 찾는다. 실행 파일 옆의 fonts 폴더를 먼저 보고,
// 없으면 위로 올라가며 DureViewer/assets/fonts (소스 폴더)를 찾는다.
std::filesystem::path locateFontDir() {
    namespace fs = std::filesystem;
    wchar_t exePath[MAX_PATH * 2] = L"";
    GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(std::size(exePath)));
    fs::path dir = fs::path(exePath).parent_path();

    std::error_code ec;
    if (fs::exists(dir / L"fonts" / kFontFiles[0], ec)) return dir / L"fonts";
    for (int depth = 0; depth < 6; ++depth) {
        const fs::path candidate = dir / L"DureViewer" / L"assets" / L"fonts";
        if (fs::exists(candidate / kFontFiles[0], ec)) return candidate;
        const fs::path parent = dir.parent_path();
        if (parent.empty() || parent == dir) break;
        dir = parent;
    }
    return {};
}

} // namespace

TextAtlas::TextAtlas(int size) : size_(size), pixels_(static_cast<std::size_t>(size) * size, 0) {
    // 함께 배포하는 글꼴을 이 프로그램에서만 쓰도록 등록한다 (시스템에 설치하지 않는다).
    const std::filesystem::path dir = locateFontDir();
    if (!dir.empty()) {
        for (const wchar_t* name : kFontFiles) {
            const std::wstring path = (dir / name).wstring();
            if (AddFontResourceExW(path.c_str(), FR_PRIVATE, nullptr) > 0) fontFiles_.push_back(path);
        }
    }
    bundled_ = !fontFiles_.empty();
    family_ = bundled_ ? kBundledFamily : kFallbackFamily;
    if (!bundled_) {
        std::fprintf(stderr, "warning: bundled font not found; using a system font\n");
    }

    // 작업용 비트맵: 글자열 하나를 그릴 수 있는 크기
    scratchWidth_ = size_;
    scratchHeight_ = 128;
    dc_ = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = scratchWidth_;
    info.bmiHeader.biHeight = -scratchHeight_; // 음수: 위에서 아래 순서
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    bitmap_ = dc_ ? CreateDIBSection(dc_, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!dc_ || !bitmap_) {
        throw std::runtime_error("text: cannot create drawing surface");
    }
    bits_ = static_cast<std::uint32_t*>(bits);
    oldBitmap_ = SelectObject(dc_, bitmap_);
    SetBkMode(dc_, TRANSPARENT);
    SetTextColor(dc_, RGB(255, 255, 255));

    reset();
}

TextAtlas::~TextAtlas() {
    if (dc_) {
        SelectObject(dc_, GetStockObject(SYSTEM_FONT));
        if (oldBitmap_) SelectObject(dc_, oldBitmap_);
    }
    for (auto& f : fonts_) DeleteObject(f.second);
    if (bitmap_) DeleteObject(bitmap_);
    if (dc_) DeleteDC(dc_);
    for (const std::wstring& path : fontFiles_) RemoveFontResourceExW(path.c_str(), FR_PRIVATE, nullptr);
}

void TextAtlas::reset() {
    std::fill(pixels_.begin(), pixels_.end(), static_cast<std::uint8_t>(0));
    entries_.clear();

    // 왼쪽 위 4x4 픽셀을 흰색으로 채워 단색 도형용으로 쓴다.
    const int white = 4;
    for (int y = 0; y < white; ++y) {
        for (int x = 0; x < white; ++x) pixels_[static_cast<std::size_t>(y) * size_ + x] = 255;
    }
    whiteU_ = whiteV_ = (white * 0.5f) / size_;
    penX_ = white + 2;
    penY_ = 0;
    rowHeight_ = white;
    dirty_ = true;
}

HFONT TextAtlas::font(int pixelSize, bool bold) {
    const auto key = std::make_pair(pixelSize, bold);
    const auto found = fonts_.find(key);
    if (found != fonts_.end()) return found->second;

    // 높이를 음수로 주면 글자 자체의 높이(픽셀) 기준이 된다.
    // ANTIALIASED_QUALITY: 색 번짐이 없는 회색조 안티에일리어싱 (텍스처로 쓰기에 알맞다).
    const HFONT f = CreateFontW(-pixelSize, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL,
                                FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                                CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                DEFAULT_PITCH | FF_DONTCARE, family_.c_str());
    if (!f) throw std::runtime_error("text: cannot create font");
    fonts_[key] = f;
    return f;
}

const TextEntry& TextAtlas::get(const std::wstring& text, int pixelSize, bool bold) {
    const auto key = std::make_pair(text, std::make_pair(pixelSize, bold));
    const auto found = entries_.find(key);
    if (found != entries_.end()) return found->second;

    // 1. 크기를 재고 작업용 비트맵에 흰 글자로 그린다.
    SelectObject(dc_, font(pixelSize, bold));
    SIZE extent{};
    GetTextExtentPoint32W(dc_, text.c_str(), static_cast<int>(text.size()), &extent);
    const int w = (std::min)(static_cast<int>(extent.cx) + 2, scratchWidth_);
    const int h = (std::min)(static_cast<int>(extent.cy), scratchHeight_);

    RECT area{ 0, 0, w, h };
    FillRect(dc_, &area, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    TextOutW(dc_, 0, 0, text.c_str(), static_cast<int>(text.size()));
    GdiFlush();

    // 2. 텍스처에서 빈 자리를 찾는다. 줄이 차면 다음 줄, 텍스처가 차면 비우고 처음부터.
    const int pad = 1;
    if (penX_ + w + pad > size_) {
        penX_ = 0;
        penY_ += rowHeight_ + pad;
        rowHeight_ = 0;
    }
    if (penY_ + h + pad > size_) {
        // 이번 프레임에 이미 내준 자리는 어긋나지만, 다음 프레임에 다시 채워지며 바로잡힌다.
        reset();
    }

    // 3. 밝기를 불투명도로 옮겨 적는다.
    for (int y = 0; y < h; ++y) {
        const std::uint32_t* src = bits_ + static_cast<std::size_t>(y) * scratchWidth_;
        std::uint8_t* dst = pixels_.data() + static_cast<std::size_t>(penY_ + y) * size_ + penX_;
        for (int x = 0; x < w; ++x) dst[x] = static_cast<std::uint8_t>((src[x] >> 8) & 0xFF);
    }

    TextEntry entry;
    entry.width = w;
    entry.height = h;
    entry.u0 = static_cast<float>(penX_) / size_;
    entry.v0 = static_cast<float>(penY_) / size_;
    entry.u1 = static_cast<float>(penX_ + w) / size_;
    entry.v1 = static_cast<float>(penY_ + h) / size_;

    penX_ += w + pad;
    rowHeight_ = (std::max)(rowHeight_, h);
    dirty_ = true;
    return entries_.emplace(key, entry).first->second;
}

bool TextAtlas::consumeDirty() {
    const bool d = dirty_;
    dirty_ = false;
    return d;
}

} // namespace dure::viewer
