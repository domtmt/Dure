#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "zmap/ZMap.h"

namespace dure::verify {

// 칸의 편차 분류
enum class CellClass : std::uint8_t {
    NoData,      // 설계 형상이 덮지 않는 칸
    Uncut,       // 미절삭: 공구가 한 번도 지나지 않은 칸 (소재 그대로). 이 프로그램의 가공 범위 밖이므로 미삭으로 보지 않는다
    InTolerance, // 공차 이내
    Excess,      // 미삭: 편차 > +공차
    Gouge,       // 과삭: 편차 < -공차
};

// 편차 = 가공 후 Z - 설계 Z. 격자는 입력 Z-map과 같다.
// 분류의 값 순서(NoData < Uncut < InTolerance < Excess < Gouge)는 "나쁜 정도"의 순서이기도 하다 (뷰어가 쓴다).
struct DeviationMap {
    int nx = 0;
    int ny = 0;
    double tolerance = 0.0;
    std::vector<double> deviation; // NoData 칸은 0. Uncut 칸은 소재 높이 - 설계 Z (참고용)
    std::vector<CellClass> cls;

    std::size_t noDataCount = 0;
    std::size_t uncutCount = 0;
    std::size_t inToleranceCount = 0;
    std::size_t excessCount = 0;
    std::size_t gougeCount = 0;
};

// 연결된 칸의 묶음. 대표 위치는 편차의 크기가 가장 큰 칸이다.
struct Region {
    std::size_t cellCount = 0;
    double x = 0.0;         // 최대 편차 위치
    double y = 0.0;
    double z = 0.0;         // 그 위치의 가공 후 Z
    double deviation = 0.0; // 최대 편차 (과삭은 음수, 미삭은 양수)
    std::uint32_t line = 0; // 그 위치의 Z를 만든 NC 줄 번호 (0이면 절삭되지 않음)
};

// 가공 후 Z-map과 설계 Z-map의 편차를 계산하고 공차로 분류한다.
// 공구가 지나지 않은 칸(cut.line이 0)은 편차와 무관하게 Uncut으로 분류한다: 툴패스가 없는 곳에는 미삭도 과삭도 없다.
// 두 격자가 다르거나 공차가 음수이면 std::invalid_argument를 던진다.
DeviationMap computeDeviation(const zmap::ZMap& cut, const zmap::ZMap& design, double tolerance);

// 지정한 분류(Gouge 또는 Excess)의 칸을 8방향 연결 영역으로 묶는다.
// 결과는 최대 편차의 크기가 큰 순서로 정렬된다.
std::vector<Region> findRegions(const DeviationMap& dev, const zmap::ZMap& cut, CellClass cls);

} // namespace dure::verify
