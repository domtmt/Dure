#pragma once

#include "geom/Aabb.h"
#include "geom/Vec3.h"

namespace dure::viewer {

// 평행 투영 카메라. 주시점(target)을 중심으로 돌고, Z축이 항상 위를 향한다.
//   yaw:   Z축 둘레의 회전 (라디안)
//   pitch: 수평면에서 올려다본 각 (라디안, -90도 ~ +90도. +90도가 위에서 내려다본 평면도)
struct Camera {
    geom::Vec3 target;         // 화면 가운데에 오는 점
    double yaw = 0.0;
    double pitch = 0.0;
    double viewHeight = 100.0; // 화면 세로에 들어오는 길이 (mm). 작을수록 확대

    geom::Vec3 sceneCenter;    // 깊이 범위 계산용: 장면의 중심과 반경
    double sceneRadius = 100.0;

    Camera() { setIso(); }

    // 표준 뷰
    void setIso(); // 등각
    void setTop(); // 평면 (위에서 아래로, X가 오른쪽 Y가 위쪽)

    // 상자 전체가 화면에 들어오도록 주시점과 확대율을 맞춘다. 방향은 그대로 둔다.
    void fit(const geom::Aabb& bounds);

    // 마우스 조작. dx, dy는 화면 픽셀 이동량 (오른쪽, 아래쪽이 +)
    void pan(double dx, double dy, int viewportHeight);
    void rotate(double dx, double dy);
    void zoom(double factor); // 1보다 작으면 확대

    // 화면 기준 방향 벡터 (세계 좌표)
    geom::Vec3 right() const;
    geom::Vec3 up() const;
    geom::Vec3 toEye() const; // 주시점에서 카메라 쪽

    // 세계 좌표 -> Vulkan 클립 좌표 변환 행렬 (열 우선 float 16개)
    void viewProjection(float out[16], int viewportWidth, int viewportHeight) const;

    // 세계 좌표의 점을 화면 픽셀 좌표로 바꾼다.
    void project(const geom::Vec3& p, int viewportWidth, int viewportHeight,
                 double& px, double& py) const;
};

} // namespace dure::viewer
