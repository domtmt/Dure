#pragma once

#include <algorithm>
#include <limits>

#include "dure/geom/Vec3.h"

namespace dure::geom {

// 축 정렬 경계 상자. 기본 생성 상태는 비어 있음(valid() == false).
struct Aabb {
    Vec3 min{std::numeric_limits<double>::max(), std::numeric_limits<double>::max(),
             std::numeric_limits<double>::max()};
    Vec3 max{std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest(),
             std::numeric_limits<double>::lowest()};

    bool valid() const { return min.x <= max.x && min.y <= max.y && min.z <= max.z; }

    void expand(const Vec3& p) {
        min = {std::min(min.x, p.x), std::min(min.y, p.y), std::min(min.z, p.z)};
        max = {std::max(max.x, p.x), std::max(max.y, p.y), std::max(max.z, p.z)};
    }

    void expand(const Aabb& b) {
        if (!b.valid()) return;
        expand(b.min);
        expand(b.max);
    }

    Vec3 size() const { return valid() ? max - min : Vec3{}; }

    // 두 상자의 겹침 여부. 1차 제거(바운딩 박스 컬링)에 사용.
    bool overlaps(const Aabb& b) const {
        return valid() && b.valid() && min.x <= b.max.x && max.x >= b.min.x && min.y <= b.max.y &&
               max.y >= b.min.y && min.z <= b.max.z && max.z >= b.min.z;
    }
};

}  // namespace dure::geom
