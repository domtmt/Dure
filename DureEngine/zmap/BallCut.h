#pragma once

#include <cstddef>

#include "geom/Vec3.h"
#include "nc/NcProgram.h"
#include "nc/Tool.h"
#include "zmap/ZMap.h"

namespace dure::zmap {

// 볼 엔드밀(반경 radius)이 공구 끝점 기준으로 start에서 end까지 직선 이동할 때,
// 위치 (x, y)에서 공구가 지나간 자리의 하면 Z를 돌려준다.
// 공구가 그 위치를 지나지 않으면 +무한대를 돌려준다.
// 하면은 양 끝점의 구와 그 사이를 잇는 원통의 아래쪽 면으로 정확히 계산한다.
double ballSweepZ(const geom::Vec3& start, const geom::Vec3& end, double radius,
                  double x, double y);

// 구간 하나를 Z-map에 절삭한다. 기존 Z보다 낮으면 갱신하고 줄 번호를 기록한다.
// 구간의 경계 상자를 공구 반경만큼 넓힌 범위의 칸만 처리한다.
// 갱신한 칸 수를 돌려준다.
std::size_t cutBall(ZMap& map, const nc::Segment& seg, double radius);

// 프로그램 전체를 절삭한다. 급속 이동은 절삭하지 않는다.
// 볼 엔드밀이 아니거나 지름이 0 이하이면 std::invalid_argument를 던진다.
// 절삭에 사용한 구간 수를 돌려준다.
std::size_t simulate(ZMap& map, const nc::NcProgram& program, const nc::Tool& tool);

} // namespace dure::zmap
