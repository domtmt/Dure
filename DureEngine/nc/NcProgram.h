#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "geom/Aabb.h"
#include "geom/Vec3.h"

namespace dure::nc {

// 이동 종류
enum class MoveType {
    Rapid,  // 급속 이동 (G00)
    Linear, // 직선 절삭 (G01)
};

// 공구 끝점 기준의 이동 구간 하나
struct Segment {
    geom::Vec3 start;
    geom::Vec3 end;
    MoveType type = MoveType::Rapid;
    int tool = 0;           // 공구 번호
    double feed = 0.0;      // 이송 속도 (mm/min). 급속 이동은 0
    std::uint32_t line = 0; // 원본 NC 파일의 줄 번호 (1부터)

    double length() const { return geom::length(end - start); }
};

// 해석된 NC 프로그램
struct NcProgram {
    std::vector<Segment> segments;

    // 지정한 종류의 구간 수
    std::size_t count(MoveType type) const {
        std::size_t n = 0;
        for (const Segment& s : segments) {
            if (s.type == type) ++n;
        }
        return n;
    }

    // 절삭 이동 길이의 합
    double cutLength() const {
        double sum = 0.0;
        for (const Segment& s : segments) {
            if (s.type == MoveType::Linear) sum += s.length();
        }
        return sum;
    }

    // 절삭 이동만의 경계 상자
    geom::Aabb cutBounds() const {
        geom::Aabb box;
        for (const Segment& s : segments) {
            if (s.type != MoveType::Linear) continue;
            box.expand(s.start);
            box.expand(s.end);
        }
        return box;
    }
};

} // namespace dure::nc
