#include "app/Overlay.h"

#include <cmath>

namespace dure::viewer {

void Overlay::begin(int viewportWidth, int viewportHeight) {
    width_ = viewportWidth > 0 ? viewportWidth : 1;
    height_ = viewportHeight > 0 ? viewportHeight : 1;
    vertices_.clear();
    backgroundCount_ = 0;
}

// 네 꼭짓점(왼쪽 위, 오른쪽 위, 오른쪽 아래, 왼쪽 아래 순서)을 삼각형 두 개로 넣는다.
void Overlay::quad(const double px[4], const double py[4], const float u[4], const float v[4],
                   const Color colors[4]) {
    static const int order[6] = { 0, 1, 2, 0, 2, 3 };
    for (int i : order) {
        Vertex2D vert{};
        // 픽셀 좌표를 화면 좌표(-1~1)로 바꾼다. Vulkan은 아래쪽이 +이므로 뒤집지 않는다.
        vert.pos[0] = static_cast<float>(2.0 * px[i] / width_ - 1.0);
        vert.pos[1] = static_cast<float>(2.0 * py[i] / height_ - 1.0);
        vert.uv[0] = u[i];
        vert.uv[1] = v[i];
        vert.color[0] = colors[i].r;
        vert.color[1] = colors[i].g;
        vert.color[2] = colors[i].b;
        vert.color[3] = colors[i].a;
        vertices_.push_back(vert);
    }
}

void Overlay::gradientRect(double x, double y, double w, double h, const Color& top,
                           const Color& bottom) {
    const double px[4] = { x, x + w, x + w, x };
    const double py[4] = { y, y, y + h, y + h };
    // 단색이므로 글자 텍스처의 흰 점을 가리킨다.
    const float u[4] = { atlas_.whiteU(), atlas_.whiteU(), atlas_.whiteU(), atlas_.whiteU() };
    const float v[4] = { atlas_.whiteV(), atlas_.whiteV(), atlas_.whiteV(), atlas_.whiteV() };
    const Color colors[4] = { top, top, bottom, bottom };
    quad(px, py, u, v, colors);
}

void Overlay::rect(double x, double y, double w, double h, const Color& color) {
    gradientRect(x, y, w, h, color, color);
}

void Overlay::line(double x0, double y0, double x1, double y1, double thickness, const Color& color) {
    const double dx = x1 - x0, dy = y1 - y0;
    const double len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-6) return;
    // 선에 수직인 방향으로 두께의 절반씩 벌려 가느다란 사각형을 만든다.
    const double nx = -dy / len * thickness * 0.5;
    const double ny = dx / len * thickness * 0.5;
    const double px[4] = { x0 + nx, x1 + nx, x1 - nx, x0 - nx };
    const double py[4] = { y0 + ny, y1 + ny, y1 - ny, y0 - ny };
    const float u[4] = { atlas_.whiteU(), atlas_.whiteU(), atlas_.whiteU(), atlas_.whiteU() };
    const float v[4] = { atlas_.whiteV(), atlas_.whiteV(), atlas_.whiteV(), atlas_.whiteV() };
    const Color colors[4] = { color, color, color, color };
    quad(px, py, u, v, colors);
}

void Overlay::text(double x, double y, const std::wstring& s, int size, const Color& color, bool bold) {
    if (s.empty()) return;
    const TextEntry& e = atlas_.get(s, size, bold);
    // 글자가 흐려지지 않도록 픽셀 경계에 맞춘다.
    const double left = std::floor(x + 0.5), top = std::floor(y + 0.5);
    const double px[4] = { left, left + e.width, left + e.width, left };
    const double py[4] = { top, top, top + e.height, top + e.height };
    const float u[4] = { e.u0, e.u1, e.u1, e.u0 };
    const float v[4] = { e.v0, e.v0, e.v1, e.v1 };
    const Color colors[4] = { color, color, color, color };
    quad(px, py, u, v, colors);
}

void Overlay::measure(const std::wstring& s, int size, bool bold, int& width, int& height) {
    if (s.empty()) {
        width = height = 0;
        return;
    }
    const TextEntry& e = atlas_.get(s, size, bold);
    width = e.width;
    height = e.height;
}

} // namespace dure::viewer
