#include "app/Camera.h"

#include <algorithm>
#include <cmath>

namespace dure::viewer {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kHalfPi = kPi / 2.0;
constexpr double kRotateSpeed = 0.4 * kPi / 180.0; // 픽셀당 회전각

} // namespace

void Camera::setIso() {
    yaw = -60.0 * kPi / 180.0;
    pitch = 30.0 * kPi / 180.0;
}

void Camera::setTop() {
    yaw = -kHalfPi;
    pitch = kHalfPi;
}

void Camera::fit(const geom::Aabb& bounds) {
    if (!bounds.valid()) return;
    target = (bounds.min + bounds.max) * 0.5;
    const double diagonal = (std::max)(geom::length(bounds.size()), 1e-6);
    viewHeight = diagonal * 1.3;
    sceneCenter = target;
    sceneRadius = diagonal * 0.5;
}

geom::Vec3 Camera::right() const {
    return geom::Vec3(-std::sin(yaw), std::cos(yaw), 0.0);
}

geom::Vec3 Camera::up() const {
    return geom::Vec3(-std::sin(pitch) * std::cos(yaw), -std::sin(pitch) * std::sin(yaw),
                      std::cos(pitch));
}

geom::Vec3 Camera::toEye() const {
    return geom::Vec3(std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw),
                      std::sin(pitch));
}

void Camera::pan(double dx, double dy, int viewportHeight) {
    if (viewportHeight <= 0) return;
    // 형상이 마우스를 따라 움직이도록 주시점을 반대로 옮긴다.
    const double mmPerPixel = viewHeight / viewportHeight;
    target = target - right() * (dx * mmPerPixel) + up() * (dy * mmPerPixel);
}

void Camera::rotate(double dx, double dy) {
    yaw -= dx * kRotateSpeed;
    pitch = std::clamp(pitch + dy * kRotateSpeed, -kHalfPi, kHalfPi);
}

void Camera::zoom(double factor) {
    viewHeight = std::clamp(viewHeight * factor, 1e-4, 1e7);
}

void Camera::viewProjection(float out[16], int viewportWidth, int viewportHeight) const {
    const double aspect = viewportHeight > 0
        ? static_cast<double>(viewportWidth) / viewportHeight : 1.0;
    const double halfH = viewHeight * 0.5;
    const double halfW = halfH * aspect;
    // 깊이 범위: 주시점을 옮겨도 장면 전체가 잘리지 않을 만큼 넉넉히 잡는다.
    const double range = sceneRadius * 4.0 + geom::length(target - sceneCenter) + viewHeight;

    const geom::Vec3 r = right();
    const geom::Vec3 u = up();
    const geom::Vec3 e = toEye();

    // 클립 좌표 (Vulkan: x 오른쪽, y 아래쪽, 깊이 0이 가까운 쪽)
    //   x = dot(p - target, right) / halfW
    //   y = -dot(p - target, up) / halfH
    //   z = 0.5 - dot(p - target, toEye) / (2 * range)
    const double m[4][4] = {
        { r.x / halfW, r.y / halfW, r.z / halfW, -geom::dot(target, r) / halfW },
        { -u.x / halfH, -u.y / halfH, -u.z / halfH, geom::dot(target, u) / halfH },
        { -e.x / (2 * range), -e.y / (2 * range), -e.z / (2 * range),
          0.5 + geom::dot(target, e) / (2 * range) },
        { 0.0, 0.0, 0.0, 1.0 },
    };
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            out[col * 4 + row] = static_cast<float>(m[row][col]);
        }
    }
}

void Camera::project(const geom::Vec3& p, int viewportWidth, int viewportHeight,
                     double& px, double& py) const {
    const double mmPerPixel = viewportHeight > 0 ? viewHeight / viewportHeight : 1.0;
    const geom::Vec3 d = p - target;
    px = viewportWidth * 0.5 + geom::dot(d, right()) / mmPerPixel;
    py = viewportHeight * 0.5 - geom::dot(d, up()) / mmPerPixel;
}

} // namespace dure::viewer
