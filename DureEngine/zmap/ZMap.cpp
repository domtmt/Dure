#include "zmap/ZMap.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace dure::zmap {

namespace {

// 격자 칸 수 상한. 메모리 과다 사용을 막는다.
constexpr double kMaxCells = 2.0e8;

// 격자점 경계 판정에 쓰는 허용 오차 (격자 간격 대비 비율)
constexpr double kIndexEps = 1e-9;

} // namespace

ZMap makeStock(const geom::Aabb& designBounds, double cell, double allowance) {
    if (!designBounds.valid()) {
        throw std::invalid_argument("ZMap: design bounds are empty");
    }
    if (!(cell > 0.0)) {
        throw std::invalid_argument("ZMap: cell size must be positive");
    }
    const geom::Vec3 size = designBounds.size();
    // 양 끝 격자점이 경계 상자의 양 끝에 오도록 칸 수를 정한다.
    const double fx = std::ceil(size.x / cell - kIndexEps) + 1.0;
    const double fy = std::ceil(size.y / cell - kIndexEps) + 1.0;
    if (fx * fy > kMaxCells) {
        throw std::invalid_argument("ZMap: grid is too large; increase cell size");
    }
    return ZMap(designBounds.min.x, designBounds.min.y, cell,
                static_cast<int>(fx), static_cast<int>(fy),
                designBounds.max.z + allowance);
}

ZMap makeDesignMap(const geom::Mesh& mesh, const ZMap& grid) {
    ZMap design(grid.originX, grid.originY, grid.cell, grid.nx, grid.ny, ZMap::kNoZ);
    if (design.nx <= 0 || design.ny <= 0) return design;

    for (const geom::Triangle& t : mesh.triangles) {
        const geom::Vec3& a = t.v[0];
        const geom::Vec3& b = t.v[1];
        const geom::Vec3& c = t.v[2];

        // XY 평면에 투영한 넓이의 2배. 0이면 수직 삼각형이므로 건너뛴다.
        // (수직 벽의 윗변은 이웃한 삼각형이 덮는다.)
        const double area2 = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (std::fabs(area2) < 1e-12) continue;

        // 삼각형의 XY 경계 상자에 들어가는 격자점 범위
        const double minX = (std::min)({ a.x, b.x, c.x });
        const double maxX = (std::max)({ a.x, b.x, c.x });
        const double minY = (std::min)({ a.y, b.y, c.y });
        const double maxY = (std::max)({ a.y, b.y, c.y });
        const int ix0 = (std::max)(0, static_cast<int>(std::ceil((minX - design.originX) / design.cell - kIndexEps)));
        const int ix1 = (std::min)(design.nx - 1, static_cast<int>(std::floor((maxX - design.originX) / design.cell + kIndexEps)));
        const int iy0 = (std::max)(0, static_cast<int>(std::ceil((minY - design.originY) / design.cell - kIndexEps)));
        const int iy1 = (std::min)(design.ny - 1, static_cast<int>(std::floor((maxY - design.originY) / design.cell + kIndexEps)));

        for (int iy = iy0; iy <= iy1; ++iy) {
            const double py = design.y(iy);
            for (int ix = ix0; ix <= ix1; ++ix) {
                const double px = design.x(ix);
                // 무게중심 좌표. 변 위의 점도 포함하도록 약간의 여유를 둔다.
                const double w0 = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) / area2;
                const double w1 = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) / area2;
                const double w2 = 1.0 - w0 - w1;
                if (w0 < -1e-9 || w1 < -1e-9 || w2 < -1e-9) continue;
                const double pz = w0 * a.z + w1 * b.z + w2 * c.z;
                double& cellZ = design.z[design.index(ix, iy)];
                if (pz > cellZ) cellZ = pz;
            }
        }
    }
    return design;
}

} // namespace dure::zmap
