#pragma once

#include <windows.h>

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace dure::viewer {

// 글자 텍스처 안에서 글자열 하나가 차지하는 자리
struct TextEntry {
    float u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f; // 텍스처 좌표
    int width = 0;  // 픽셀 크기
    int height = 0;
};

// 글자열을 글꼴로 그려 한 장의 텍스처(1바이트/픽셀)에 모아 둔다.
// 글꼴은 함께 배포하는 Pretendard(SIL OFL 1.1)를 쓰고, 파일을 찾지 못하면 Windows 기본 글꼴을 쓴다.
// 글자를 그리는 일은 Windows(GDI)에 맡기므로 한글을 포함한 모든 글자를 쓸 수 있다.
class TextAtlas {
public:
    explicit TextAtlas(int size);
    ~TextAtlas();

    TextAtlas(const TextAtlas&) = delete;
    TextAtlas& operator=(const TextAtlas&) = delete;

    // 글자열의 자리를 돌려준다. 처음 보는 글자열이면 그려서 텍스처에 추가한다.
    // pixelSize는 글자 높이(픽셀), bold는 굵은 글씨.
    const TextEntry& get(const std::wstring& text, int pixelSize, bool bold);

    // 단색 사각형과 선을 그릴 때 쓰는 흰 점의 텍스처 좌표
    float whiteU() const { return whiteU_; }
    float whiteV() const { return whiteV_; }

    int size() const { return size_; }
    const std::uint8_t* pixels() const { return pixels_.data(); }

    // 마지막 호출 이후 텍스처 내용이 바뀌었으면 true를 돌려주고 표시를 지운다.
    bool consumeDirty();

    bool usingBundledFont() const { return bundled_; }

private:
    HFONT font(int pixelSize, bool bold);
    void reset(); // 텍스처를 비우고 흰 점만 남긴다

    int size_ = 0;
    std::vector<std::uint8_t> pixels_;
    bool dirty_ = true;
    bool bundled_ = false;
    float whiteU_ = 0.0f;
    float whiteV_ = 0.0f;

    // 선반 방식 배치: 왼쪽에서 오른쪽으로 채우고, 꽉 차면 다음 줄로 내려간다.
    int penX_ = 0;
    int penY_ = 0;
    int rowHeight_ = 0;

    std::vector<std::wstring> fontFiles_; // 이 프로그램에만 등록한 글꼴 파일
    std::wstring family_;
    std::map<std::pair<int, bool>, HFONT> fonts_;
    std::map<std::pair<std::wstring, std::pair<int, bool>>, TextEntry> entries_;

    // 글자를 그리는 작업용 비트맵
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ oldBitmap_ = nullptr;
    std::uint32_t* bits_ = nullptr;
    int scratchWidth_ = 0;
    int scratchHeight_ = 0;
};

} // namespace dure::viewer
