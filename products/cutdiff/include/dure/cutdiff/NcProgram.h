#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "dure/geom/Aabb.h"
#include "dure/geom/Vec3.h"

namespace dure::cutdiff {

enum class MoveType { Rapid, Linear };

// 공구 끝점의 직선 이동 한 구간.
struct Segment {
    geom::Vec3 start;
    geom::Vec3 end;
    MoveType type{MoveType::Rapid};
    int toolNumber{0};
    double feed{0.0};
    std::uint32_t line{0};  // 원본 NC 파일의 줄 번호(1부터). 과삭 위치 역추적에 사용.

    double length() const { return (end - start).length(); }
};

struct NcProgram {
    std::vector<Segment> segments;

    std::size_t count(MoveType type) const {
        std::size_t n = 0;
        for (const auto& s : segments) n += (s.type == type) ? 1 : 0;
        return n;
    }

    double cutLength() const {
        double sum = 0.0;
        for (const auto& s : segments) {
            if (s.type == MoveType::Linear) sum += s.length();
        }
        return sum;
    }

    // 절삭 이동(G01)만의 경계 상자.
    geom::Aabb cutBounds() const {
        geom::Aabb b;
        for (const auto& s : segments) {
            if (s.type != MoveType::Linear) continue;
            b.expand(s.start);
            b.expand(s.end);
        }
        return b;
    }
};

struct NcParseResult {
    NcProgram program;
    std::vector<std::string> warnings;
};

}  // namespace dure::cutdiff
