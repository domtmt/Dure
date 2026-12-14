#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "gfx/Renderer.h"
#include "platform/TextAtlas.h"

namespace dure::viewer {

// 색 (0~1)
struct Color {
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
};

// 화면 위에 겹쳐 그리는 2차원 요소(사각형, 선, 글자)를 삼각형으로 모은다.
// 좌표는 뷰 영역의 픽셀(왼쪽 위가 원점, 아래쪽이 +)이다.
class Overlay {
public:
    explicit Overlay(TextAtlas& atlas) : atlas_(atlas) {}

    // 매 프레임 시작할 때 부른다.
    void begin(int viewportWidth, int viewportHeight);

    // 여기까지 넣은 요소는 3차원 형상 뒤(배경)에, 이후 요소는 앞에 그린다.
    void endBackground() { backgroundCount_ = static_cast<std::uint32_t>(vertices_.size()); }

    void rect(double x, double y, double w, double h, const Color& color);
    // 위쪽과 아래쪽 색이 다른 사각형 (세로 그라데이션)
    void gradientRect(double x, double y, double w, double h, const Color& top, const Color& bottom);
    void line(double x0, double y0, double x1, double y1, double thickness, const Color& color);

    // (x, y)를 왼쪽 위로 하여 글자를 그린다. size는 글자 높이(픽셀).
    void text(double x, double y, const std::wstring& s, int size, const Color& color, bool bold = false);
    // 글자열이 차지하는 가로, 세로 크기 (픽셀)
    void measure(const std::wstring& s, int size, bool bold, int& width, int& height);

    const std::vector<Vertex2D>& vertices() const { return vertices_; }
    std::uint32_t backgroundCount() const { return backgroundCount_; }

private:
    void quad(const double px[4], const double py[4], const float u[4], const float v[4],
              const Color colors[4]);

    TextAtlas& atlas_;
    int width_ = 1;
    int height_ = 1;
    std::uint32_t backgroundCount_ = 0;
    std::vector<Vertex2D> vertices_;
};

} // namespace dure::viewer
