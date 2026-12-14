#include "zmap/BallCut.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace dure::zmap {

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

// 중심 c, 반경 r인 구의 (x, y)에서의 하면 Z. 닿지 않으면 +무한대.
double sphereLowZ(const geom::Vec3& c, double r, double x, double y) {
    const double dx = x - c.x;
    const double dy = y - c.y;
    const double h2 = r * r - dx * dx - dy * dy;
    if (h2 < 0.0) return kInf;
    return c.z - std::sqrt(h2);
}

} // namespace

double ballSweepZ(const geom::Vec3& start, const geom::Vec3& end, double radius,
                  double x, double y) {
    // NC 좌표는 공구 끝점 기준이므로 구 중심은 반경만큼 위에 있다.
    const geom::Vec3 c0(start.x, start.y, start.z + radius);
    const geom::Vec3 c1(end.x, end.y, end.z + radius);

    // 양 끝점의 구
    double z = (std::min)(sphereLowZ(c0, radius, x, y), sphereLowZ(c1, radius, x, y));

    // 두 구 중심을 잇는 원통의 아래쪽 면
    const geom::Vec3 axis = c1 - c0;
    const double len = geom::length(axis);
    if (len < 1e-12) return z;
    const geom::Vec3 u = axis * (1.0 / len);
    const double horiz2 = u.x * u.x + u.y * u.y; // 축의 수평 성분 제곱
    if (horiz2 < 1e-12) return z;                // 수직 이동: 원통에는 아래쪽 면이 없다

    // 점 p = (x, y, c0.z + t)가 축에서 radius만큼 떨어지는 t를 구한다.
    //   |w|^2 - (w.u)^2 = r^2,  w = p - c0 = (a, b, t)
    //   horiz2 * t^2 - 2 m uz t + (a^2 + b^2 - m^2 - r^2) = 0,  m = a ux + b uy
    const double a = x - c0.x;
    const double b = y - c0.y;
    const double m = a * u.x + b * u.y;
    const double k = a * a + b * b - m * m - radius * radius;
    const double disc = m * m * u.z * u.z - horiz2 * k;
    if (disc < 0.0) return z;
    const double t = (m * u.z - std::sqrt(disc)) / horiz2; // 두 근 중 아래쪽

    // 접점의 축 방향 위치가 구간 안에 있을 때만 원통 면이 유효하다.
    // 구간 밖이면 그 위치의 하면은 끝점의 구가 결정한다.
    const double s = m + t * u.z;
    if (s >= 0.0 && s <= len) {
        z = (std::min)(z, c0.z + t);
    }
    return z;
}

std::size_t cutBall(ZMap& map, const nc::Segment& seg, double radius) {
    if (map.nx <= 0 || map.ny <= 0) return 0;

    // 1차 제거: 구간의 XY 경계 상자를 공구 반경만큼 넓힌 범위의 칸만 처리
    const double minX = (std::min)(seg.start.x, seg.end.x) - radius;
    const double maxX = (std::max)(seg.start.x, seg.end.x) + radius;
    const double minY = (std::min)(seg.start.y, seg.end.y) - radius;
    const double maxY = (std::max)(seg.start.y, seg.end.y) + radius;

    // 격자 범위를 크게 벗어난 값이 정수 변환에서 넘치지 않도록 먼저 실수 범위로 자른다.
    const auto clampIndex = [](double v, int hi) {
        return static_cast<int>((std::min)((std::max)(v, 0.0), static_cast<double>(hi)));
    };
    const double fx0 = std::floor((minX - map.originX) / map.cell);
    const double fx1 = std::ceil((maxX - map.originX) / map.cell);
    const double fy0 = std::floor((minY - map.originY) / map.cell);
    const double fy1 = std::ceil((maxY - map.originY) / map.cell);
    if (fx1 < 0.0 || fy1 < 0.0 || fx0 > map.nx - 1 || fy0 > map.ny - 1) return 0;
    const int ix0 = clampIndex(fx0, map.nx - 1);
    const int ix1 = clampIndex(fx1, map.nx - 1);
    const int iy0 = clampIndex(fy0, map.ny - 1);
    const int iy1 = clampIndex(fy1, map.ny - 1);

    std::size_t updated = 0;
    for (int iy = iy0; iy <= iy1; ++iy) {
        const double y = map.y(iy);
        for (int ix = ix0; ix <= ix1; ++ix) {
            const double toolZ = ballSweepZ(seg.start, seg.end, radius, map.x(ix), y);
            const std::size_t i = map.index(ix, iy);
            if (toolZ < map.z[i]) {
                map.z[i] = toolZ;
                map.line[i] = seg.line;
                ++updated;
            }
        }
    }
    return updated;
}

std::size_t simulate(ZMap& map, const nc::NcProgram& program, const nc::Tool& tool) {
    if (tool.type != nc::ToolType::Ball) {
        throw std::invalid_argument("simulate: only ball end mills are supported");
    }
    if (!(tool.diameter > 0.0)) {
        throw std::invalid_argument("simulate: tool diameter must be positive");
    }
    const double radius = tool.radius();
    std::size_t cuts = 0;
    for (const nc::Segment& seg : program.segments) {
        if (seg.type != nc::MoveType::Linear) continue; // 급속 이동은 절삭하지 않음
        cutBall(map, seg, radius);
        ++cuts;
    }
    return cuts;
}

} // namespace dure::zmap
