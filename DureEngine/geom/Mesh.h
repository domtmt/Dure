#pragma once

#include <vector>

#include "geom/Aabb.h"
#include "geom/Vec3.h"

namespace dure::geom {

// 삼각형 하나. 꼭짓점 3개.
struct Triangle {
    Vec3 v[3];
};

// 삼각형 집합으로 표현한 형상
struct Mesh {
    std::vector<Triangle> triangles;

    // 전체 꼭짓점의 경계 상자
    Aabb bounds() const {
        Aabb box;
        for (const Triangle& t : triangles) {
            box.expand(t.v[0]);
            box.expand(t.v[1]);
            box.expand(t.v[2]);
        }
        return box;
    }
};

} // namespace dure::geom
