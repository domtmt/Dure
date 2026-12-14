#pragma once

#include <array>
#include <vector>

#include "dure/geom/Aabb.h"
#include "dure/geom/Vec3.h"

namespace dure::geom {

struct Triangle {
    std::array<Vec3, 3> v;
};

// 삼각형 Mesh. M1에서는 정점 공유 없이 삼각형 목록으로 보관.
struct Mesh {
    std::vector<Triangle> triangles;

    Aabb bounds() const {
        Aabb b;
        for (const auto& t : triangles) {
            for (const auto& p : t.v) b.expand(p);
        }
        return b;
    }
};

}  // namespace dure::geom
