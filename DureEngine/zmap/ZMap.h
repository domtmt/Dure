#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "geom/Aabb.h"
#include "geom/Mesh.h"
#include "util/Progress.h"

namespace dure::zmap {

// XY 격자의 격자점마다 Z값과 그 Z를 만든 NC 줄 번호를 보관한다.
// 격자점 (ix, iy)의 좌표는 (originX + ix * cell, originY + iy * cell)이다.
struct ZMap {
    // 값이 없는 칸을 나타내는 Z (설계 형상이 덮지 않는 칸)
    static constexpr double kNoZ = std::numeric_limits<double>::lowest();

    double originX = 0.0;
    double originY = 0.0;
    double cell = 1.0; // 격자 간격 (mm)
    int nx = 0;        // 가로 칸 수
    int ny = 0;        // 세로 칸 수
    std::vector<double> z;
    std::vector<std::uint32_t> line; // 0이면 절삭되지 않은 칸

    ZMap() = default;
    ZMap(double originX_, double originY_, double cell_, int nx_, int ny_, double initialZ)
        : originX(originX_), originY(originY_), cell(cell_), nx(nx_), ny(ny_),
          z(static_cast<std::size_t>(nx_) * static_cast<std::size_t>(ny_), initialZ),
          line(static_cast<std::size_t>(nx_) * static_cast<std::size_t>(ny_), 0) {}

    std::size_t index(int ix, int iy) const {
        return static_cast<std::size_t>(iy) * static_cast<std::size_t>(nx)
             + static_cast<std::size_t>(ix);
    }
    double x(int ix) const { return originX + ix * cell; }
    double y(int iy) const { return originY + iy * cell; }

    // 같은 격자(원점, 간격, 칸 수)인지 여부
    bool sameGrid(const ZMap& o) const {
        return originX == o.originX && originY == o.originY && cell == o.cell
            && nx == o.nx && ny == o.ny;
    }
};

// 소재 초기화: 설계 형상 경계 상자의 XY 범위를 덮고,
// 상면 Z에 여유량을 더한 높이의 평면 블록을 만든다.
// 경계 상자가 비어 있거나 격자 간격이 0 이하이면 std::invalid_argument를 던진다.
ZMap makeStock(const geom::Aabb& designBounds, double cell, double allowance);

// 설계 Z-map: 삼각형을 grid와 같은 격자에 투영하여 칸마다 가장 높은 Z를 기록한다.
// 어떤 삼각형도 덮지 않는 칸은 ZMap::kNoZ로 남는다.
// progress를 주면 진행 상황을 알린다 (util/Progress.h). 여러 스레드가 일하지만 한 번에 하나씩만 부른다.
ZMap makeDesignMap(const geom::Mesh& mesh, const ZMap& grid, const util::Progress& progress = {});

} // namespace dure::zmap
