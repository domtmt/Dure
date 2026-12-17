#include "zmap/BallCut.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "util/Parallel.h"

namespace dure::zmap {

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

// 중심 c, 반경 r인 구의 (x, y)에서의 하면 Z. 닿지 않으면 +무한대.
double sphereLowZ(const geom::Vec3& c, double r, double x, double y) {
    const double dx = x - c.x;
    const double dy = y - c.y;
    const double h2 = r * r - dx * dx - dy * dy;
    if (h2 < 0.0) return kInf;
    return c.z - std::sqrt(h2);
}

} // namespace

double ballSweepZ(const geom::Vec3& start, const geom::Vec3& end, double radius,
                  double x, double y) {
    // NC 좌표는 공구 끝점 기준이므로 구 중심은 반경만큼 위에 있다.
    const geom::Vec3 c0(start.x, start.y, start.z + radius);
    const geom::Vec3 c1(end.x, end.y, end.z + radius);

    // 양 끝점의 구
    double z = (std::min)(sphereLowZ(c0, radius, x, y), sphereLowZ(c1, radius, x, y));

    // 두 구 중심을 잇는 원통의 아래쪽 면
    const geom::Vec3 axis = c1 - c0;
    const double len = geom::length(axis);
    if (len < 1e-12) return z;
    const geom::Vec3 u = axis * (1.0 / len);
    const double horiz2 = u.x * u.x + u.y * u.y; // 축의 수평 성분 제곱
    if (horiz2 < 1e-12) return z;                // 수직 이동: 원통에는 아래쪽 면이 없다

    // 점 p = (x, y, c0.z + t)가 축에서 radius만큼 떨어지는 t를 구한다.
    //   |w|^2 - (w.u)^2 = r^2,  w = p - c0 = (a, b, t)
    //   horiz2 * t^2 - 2 m uz t + (a^2 + b^2 - m^2 - r^2) = 0,  m = a ux + b uy
    const double a = x - c0.x;
    const double b = y - c0.y;
    const double m = a * u.x + b * u.y;
    const double k = a * a + b * b - m * m - radius * radius;
    const double disc = m * m * u.z * u.z - horiz2 * k;
    if (disc < 0.0) return z;
    const double t = (m * u.z - std::sqrt(disc)) / horiz2; // 두 근 중 아래쪽

    // 접점의 축 방향 위치가 구간 안에 있을 때만 원통 면이 유효하다.
    // 구간 밖이면 그 위치의 하면은 끝점의 구가 결정한다.
    const double s = m + t * u.z;
    if (s >= 0.0 && s <= len) {
        z = (std::min)(z, c0.z + t);
    }
    return z;
}

namespace {

// "갱신하지 않는 것이 확실한 칸"을 제곱근 없이 가려낼 때 두는 여유 (mm).
// 이 값보다 작은 차이는 가려내지 않고 정확한 식으로 계산해 비교하므로, 결과는 여유와 무관하다.
constexpr double kSkipMargin = 1e-9;

// 구간 하나를 절삭하되 줄(iy)이 [row0, row1]인 칸만 처리한다. 갱신한 횟수를 돌려준다.
// skipStartSphere: 시작점의 구를 계산하지 않는다. 바로 앞 구간이 같은 점에서 끝나 그 구를 이미 깎았을 때만 켠다
// (같은 구를 다시 깎아도 더 낮아지는 칸이 없으므로 결과가 같다).
//
// 칸마다 ballSweepZ를 부르는 것과 결과(Z, 줄 번호)가 같다. 계산량만 줄인다:
//   1. 구와 원통을 따로 처리하고, 줄마다 각자가 닿는 X 범위만 본다.
//      구는 그 줄에서의 반지름 sqrt(r^2 - dy^2) 안쪽만, 원통은 접점이 구간 안에 올 수 있는 좁은 띠만 본다.
//      (짧은 구간이 촘촘히 이어지는 곡면 가공에서는 원통이 닿는 띠가 구의 범위보다 훨씬 좁다.)
//   2. 이미 더 낮게 깎인 칸은 제곱근과 나눗셈을 하기 전에 걸러 낸다. 대부분의 칸이 여기서 끝난다.
std::size_t cutBallRows(ZMap& map, const nc::Segment& seg, double radius, int row0, int row1,
                        bool skipStartSphere) {
    if (map.nx <= 0 || map.ny <= 0) return 0;

    // 1차 제거: 구간의 XY 경계 상자를 공구 반경만큼 넓힌 범위의 칸만 처리
    const double minX = (std::min)(seg.start.x, seg.end.x) - radius;
    const double maxX = (std::max)(seg.start.x, seg.end.x) + radius;
    const double minY = (std::min)(seg.start.y, seg.end.y) - radius;
    const double maxY = (std::max)(seg.start.y, seg.end.y) + radius;

    // 격자 범위를 크게 벗어난 값이 정수 변환에서 넘치지 않도록 먼저 실수 범위로 자른다.
    const auto clampIndex = [](double v, int hi) {
        return static_cast<int>((std::min)((std::max)(v, 0.0), static_cast<double>(hi)));
    };
    const double fx0 = std::floor((minX - map.originX) / map.cell);
    const double fx1 = std::ceil((maxX - map.originX) / map.cell);
    const double fy0 = std::floor((minY - map.originY) / map.cell);
    const double fy1 = std::ceil((maxY - map.originY) / map.cell);
    if (fx1 < 0.0 || fy1 < 0.0 || fx0 > map.nx - 1 || fy0 > map.ny - 1) return 0;
    const int ix0 = clampIndex(fx0, map.nx - 1);
    const int ix1 = clampIndex(fx1, map.nx - 1);
    const int iy0 = (std::max)(clampIndex(fy0, map.ny - 1), row0);
    const int iy1 = (std::min)(clampIndex(fy1, map.ny - 1), row1);
    if (iy0 > iy1) return 0;

    // X 범위 [lo, hi] (mm)를 한 칸씩 여유를 둔 칸 번호로 바꾸고 경계 상자 안으로 자른다.
    // 여유로 들어온 바깥 칸은 칸마다의 정확한 판정에서 걸러진다.
    const auto columns = [&](double lo, double hi, int& first, int& last) {
        const double f0 = std::floor((lo - map.originX) / map.cell) - 1.0;
        const double f1 = std::ceil((hi - map.originX) / map.cell) + 1.0;
        first = (std::max)(ix0, clampIndex(f0, map.nx - 1));
        last = (f1 < 0.0) ? -1 : (std::min)(ix1, clampIndex(f1, map.nx - 1));
    };

    // NC 좌표는 공구 끝점 기준이므로 구 중심은 반경만큼 위에 있다.
    const geom::Vec3 c0(seg.start.x, seg.start.y, seg.start.z + radius);
    const geom::Vec3 c1(seg.end.x, seg.end.y, seg.end.z + radius);

    // 원통(두 구 중심을 잇는 축)의 상수. 식은 ballSweepZ와 같다.
    const geom::Vec3 axis = c1 - c0;
    const double len = geom::length(axis);
    geom::Vec3 u;
    double horiz2 = 0.0;
    if (len >= 1e-12) {
        u = axis * (1.0 / len);
        horiz2 = u.x * u.x + u.y * u.y;
    }
    const bool hasCylinder = len >= 1e-12 && horiz2 >= 1e-12; // 수직 이동은 원통에 아래쪽 면이 없다
    // 원통의 접점이 구간 안(축 방향 위치 0 ~ len)에 있으려면, 그 칸의 m = a ux + b uy가 이 범위에 있어야 한다.
    //   접점 w = s u + r n (n은 축에 수직인 단위 벡터)에서 m = s horiz2 - r nz uz 이고 |nz| <= sqrt(horiz2) 이다.
    const double mSlack = radius * std::fabs(u.z) * std::sqrt(horiz2) + kSkipMargin;
    const double mLo = -mSlack, mHi = len * horiz2 + mSlack;

    std::size_t updated = 0;
    const geom::Vec3* centers[2] = { &c0, &c1 };
    for (int iy = iy0; iy <= iy1; ++iy) {
        const double y = map.y(iy);
        double* zRow = map.z.data() + map.index(0, iy);
        std::uint32_t* lineRow = map.line.data() + map.index(0, iy);

        // 양 끝점의 구
        for (int which = skipStartSphere ? 1 : 0; which < 2; ++which) {
            const geom::Vec3& c = *centers[which];
            const double dy = y - c.y;
            const double reach2 = radius * radius - dy * dy;
            if (reach2 < 0.0) continue; // 이 줄에는 구가 닿지 않는다
            const double reach = std::sqrt(reach2);
            int first = 0, last = -1;
            columns(c.x - reach, c.x + reach, first, last);
            for (int ix = first; ix <= last; ++ix) {
                const double dx = map.x(ix) - c.x;
                const double h2 = radius * radius - dx * dx - dy * dy;
                if (h2 < 0.0) continue;
                // 갱신 조건은 c.z - sqrt(h2) < z, 곧 sqrt(h2) > c.z - z 이다. 확실히 아니면 제곱근 없이 넘어간다.
                const double depth = c.z - zRow[ix] - kSkipMargin;
                if (depth > 0.0 && h2 < depth * depth) continue;
                const double toolZ = c.z - std::sqrt(h2);
                if (toolZ < zRow[ix]) {
                    zRow[ix] = toolZ;
                    lineRow[ix] = seg.line;
                    ++updated;
                }
            }
        }

        // 두 구 사이를 잇는 원통의 아래쪽 면
        if (!hasCylinder) continue;
        const double b = y - c0.y;
        int first = ix0, last = ix1;
        if (std::fabs(u.x) > 1e-9) {
            // m = (x - c0.x) ux + b uy 가 [mLo, mHi]에 드는 X 범위
            const double xa = c0.x + (mLo - b * u.y) / u.x;
            const double xb = c0.x + (mHi - b * u.y) / u.x;
            columns((std::min)(xa, xb), (std::max)(xa, xb), first, last);
        } else {
            // 축이 Y 방향: m이 줄 안에서 (거의) 변하지 않는다. 범위 밖이 확실한 줄만 건너뛴다.
            const double m = b * u.y;
            const double spread = std::fabs(u.x) * (maxX - minX);
            if (m + spread < mLo || m - spread > mHi) continue;
        }
        for (int ix = first; ix <= last; ++ix) {
            const double a = map.x(ix) - c0.x;
            const double m = a * u.x + b * u.y;
            const double k = a * a + b * b - m * m - radius * radius;
            const double disc = m * m * u.z * u.z - horiz2 * k;
            if (disc < 0.0) continue;
            // 갱신 조건은 c0.z + t < z, t = (m uz - sqrt(disc)) / horiz2, 곧 sqrt(disc) > m uz - (z - c0.z) horiz2 이다.
            const double need = m * u.z - (zRow[ix] - c0.z) * horiz2 - kSkipMargin;
            if (need > 0.0 && disc < need * need) continue;
            const double t = (m * u.z - std::sqrt(disc)) / horiz2; // 두 근 중 아래쪽
            // 접점의 축 방향 위치가 구간 안에 있을 때만 원통 면이 유효하다.
            const double s = m + t * u.z;
            if (s >= 0.0 && s <= len) {
                const double toolZ = c0.z + t;
                if (toolZ < zRow[ix]) {
                    zRow[ix] = toolZ;
                    lineRow[ix] = seg.line;
                    ++updated;
                }
            }
        }
    }
    return updated;
}

// 칸 수가 이보다 적으면 스레드 하나로 절삭한다 (스레드를 만드는 시간이 더 크다).
constexpr std::size_t kParallelMinCells = 200000;

// 절삭할 때 스레드 하나에 돌아가는 줄 묶음의 수
constexpr std::size_t kBandsPerThread = 4;

} // namespace

std::size_t cutBall(ZMap& map, const nc::Segment& seg, double radius) {
    return cutBallRows(map, seg, radius, 0, map.ny - 1, false);
}

std::size_t simulate(ZMap& map, const nc::NcProgram& program, const nc::Tool& tool,
                     const CutProgress& progress) {
    if (tool.type != nc::ToolType::Ball) {
        throw std::invalid_argument("simulate: only ball end mills are supported");
    }
    if (!(tool.diameter > 0.0)) {
        throw std::invalid_argument("simulate: tool diameter must be positive");
    }
    const double radius = tool.radius();
    std::size_t cuts = 0;
    for (const nc::Segment& seg : program.segments) {
        if (seg.type == nc::MoveType::Linear) ++cuts; // 급속 이동은 절삭하지 않음
    }
    if (cuts == 0 || map.ny <= 0) return cuts;

    // 격자의 줄(iy)을 여러 묶음으로 나누고, 묶음마다 스레드 하나가 맡는다.
    // 각 스레드는 모든 구간을 프로그램 순서대로 처리하되 자기 묶음의 줄에만 쓴다.
    // 칸 하나에서 보면 구간이 지나가는 순서가 그대로이므로, 스레드 하나로 한 것과 Z와 줄 번호가 같다.
    // 공구 경로가 몰린 묶음이 오래 걸리므로, 묶음을 스레드 수보다 잘게 나눠 먼저 끝난 스레드가 다음 것을 가져가게 한다.
    const std::size_t bands = map.z.size() < kParallelMinCells
        ? 1 : (std::min)(util::threadCount() * kBandsPerThread, static_cast<std::size_t>(map.ny));
    // 진행률: (묶음, 구간) 쌍을 몇 개 처리했는지 센다. 공구 경로가 없는 묶음은 금방 지나가므로 고르게 오르지는 않는다.
    constexpr std::size_t kReportEvery = 2048; // 구간을 이만큼 처리할 때마다 알린다
    const double totalWork = static_cast<double>(bands) * static_cast<double>(program.segments.size());
    std::atomic<std::uint64_t> doneWork{ 0 };
    std::atomic<bool> stop{ false };
    const auto report = [&](std::size_t count) {
        const std::uint64_t done = doneWork.fetch_add(count) + count;
        if (progress && !progress((std::min)(1.0, static_cast<double>(done) / totalWork))) stop = true;
    };

    util::parallelFor(bands, [&](std::size_t band) {
        const int row0 = static_cast<int>(band * static_cast<std::size_t>(map.ny) / bands);
        const int row1 = static_cast<int>((band + 1) * static_cast<std::size_t>(map.ny) / bands) - 1;
        // 바로 앞의 절삭 구간이 이 구간의 시작점에서 끝났으면 그 점의 구는 이미 깎았으므로 다시 계산하지 않는다.
        const nc::Segment* previous = nullptr; // 바로 앞 구간이 절삭 구간일 때만
        std::size_t pending = 0;               // 아직 알리지 않은 구간 수
        for (const nc::Segment& seg : program.segments) {
            if (++pending == kReportEvery) {
                report(pending);
                pending = 0;
                if (stop.load()) return; // 그만두라는 요청
            }
            if (seg.type != nc::MoveType::Linear) {
                previous = nullptr;
                continue;
            }
            const bool chained = previous && previous->end.x == seg.start.x && previous->end.y == seg.start.y &&
                                 previous->end.z == seg.start.z;
            cutBallRows(map, seg, radius, row0, row1, chained);
            previous = &seg;
        }
        report(pending);
    });
    return cuts;
}

} // namespace dure::zmap
