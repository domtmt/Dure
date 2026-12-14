#pragma once

#include <algorithm>
#include <limits>

#include "geom/Vec3.h"

namespace dure::geom {

// 축 정렬 경계 상자. 기본 생성 시 비어 있는 상태(min > max)이다.
struct Aabb {
    Vec3 min{ (std::numeric_limits<double>::max)(),
              (std::numeric_limits<double>::max)(),
              (std::numeric_limits<double>::max)() };
    Vec3 max{ std::numeric_limits<double>::lowest(),
              std::numeric_limits<double>::lowest(),
              std::numeric_limits<double>::lowest() };

    // 점이 하나라도 들어 있으면 true
    bool valid() const {
        return min.x <= max.x && min.y <= max.y && min.z <= max.z;
    }

    // 점을 포함하도록 확장
    void expand(const Vec3& p) {
        min.x = (std::min)(min.x, p.x);
        min.y = (std::min)(min.y, p.y);
        min.z = (std::min)(min.z, p.z);
        max.x = (std::max)(max.x, p.x);
        max.y = (std::max)(max.y, p.y);
        max.z = (std::max)(max.z, p.z);
    }

    // 다른 상자를 포함하도록 확장. 비어 있는 상자는 무시한다.
    void expand(const Aabb& b) {
        if (!b.valid()) return;
        expand(b.min);
        expand(b.max);
    }

    // 각 축 방향 크기. 비어 있으면 0 벡터.
    Vec3 size() const {
        return valid() ? max - min : Vec3();
    }

    // 두 상자가 겹치는지 여부 (경계가 맞닿는 경우 포함)
    bool overlaps(const Aabb& b) const {
        if (!valid() || !b.valid()) return false;
        return min.x <= b.max.x && max.x >= b.min.x
            && min.y <= b.max.y && max.y >= b.min.y
            && min.z <= b.max.z && max.z >= b.min.z;
    }
};

} // namespace dure::geom
