#pragma once

#include "geom/Aabb.h"
#include "geom/Vec3.h"

namespace dure::viewer {

// 표준 뷰. 이름은 보는 사람이 서 있는 쪽이다 (정면 = -Y 쪽에서 +Y 방향으로 본다).
enum class StandardView {
    Iso,    // 등각
    Top,    // 평면: 위에서 아래로. X가 오른쪽, Y가 위쪽
    Bottom, // 저면: 아래에서 위로. X가 오른쪽, Y가 아래쪽
    Front,  // 정면: X가 오른쪽, Z가 위쪽
    Back,   // 배면: X가 왼쪽, Z가 위쪽
    Left,   // 좌측면: -X 쪽에서 본다. Y가 왼쪽, Z가 위쪽
    Right,  // 우측면: +X 쪽에서 본다. Y가 오른쪽, Z가 위쪽
};

// 평행 투영 카메라. 주시점(target)을 중심으로 돈다.
// 방향은 서로 수직인 단위 벡터 셋(화면의 오른쪽, 위쪽, 보는 사람 쪽)으로 보관한다.
// 각도 두 개(Z축 둘레, 올려다본 각)로 보관하면 위아래 90도에서 더 돌릴 수 없으므로 이렇게 했다.
// 회전은 화면 기준이라 어느 방향으로든 끝없이 돌릴 수 있고, 그 대신 Z축이 화면 위쪽에 고정되지 않는다.
// 기울어진 화면은 표준 뷰(setStandard)로 되돌린다.
struct Camera {
    geom::Vec3 target;         // 화면 가운데에 오는 점
    double viewHeight = 100.0; // 화면 세로에 들어오는 길이 (mm). 작을수록 확대

    geom::Vec3 sceneCenter;    // 깊이 범위 계산용: 장면의 중심과 반경
    double sceneRadius = 100.0;

    Camera() { setStandard(StandardView::Iso); }

    // 표준 뷰로 방향을 바꾼다. 주시점과 확대율은 그대로 둔다.
    void setStandard(StandardView view);

    // 상자 전체가 화면에 들어오도록 주시점과 확대율을 맞춘다. 방향은 그대로 둔다.
    void fit(const geom::Aabb& bounds);

    // 마우스 조작. dx, dy는 화면 픽셀 이동량 (오른쪽, 아래쪽이 +)
    void pan(double dx, double dy, int viewportHeight);
    // 가로로 끌면 화면의 위쪽 축 둘레로, 세로로 끌면 화면의 오른쪽 축 둘레로 돈다. 한계가 없다.
    void rotate(double dx, double dy);
    void zoom(double factor); // 1보다 작으면 확대

    // 화면 기준 방향 벡터 (세계 좌표, 길이 1)
    geom::Vec3 right() const { return right_; }
    geom::Vec3 up() const { return up_; }
    geom::Vec3 toEye() const { return toEye_; } // 주시점에서 카메라 쪽

    // 세계 좌표 -> Vulkan 클립 좌표 변환 행렬 (열 우선 float 16개)
    // towardEye(mm)만큼 형상을 보는 사람 쪽으로 당긴 것처럼 깊이만 바꾼다 (화면 위치는 그대로).
    // 면 위에 놓인 선을 그릴 때 쓴다.
    void viewProjection(float out[16], int viewportWidth, int viewportHeight,
                        double towardEye = 0.0) const;

    // 세계 좌표의 점을 화면 픽셀 좌표로 바꾼다.
    void project(const geom::Vec3& p, int viewportWidth, int viewportHeight,
                 double& px, double& py) const;

private:
    // Z축이 화면 위쪽을 향하는 방향으로 맞춘다.
    //   yaw:   Z축 둘레의 회전 (라디안)
    //   pitch: 수평면에서 올려다본 각 (라디안. +90도가 위에서 내려다본 평면도)
    void setAngles(double yaw, double pitch);
    // 계산 오차가 쌓여 세 벡터가 수직에서 벗어나지 않도록 다시 맞춘다.
    void orthonormalize();

    geom::Vec3 right_{ 1.0, 0.0, 0.0 };
    geom::Vec3 up_{ 0.0, 1.0, 0.0 };
    geom::Vec3 toEye_{ 0.0, 0.0, 1.0 };
};

} // namespace dure::viewer
