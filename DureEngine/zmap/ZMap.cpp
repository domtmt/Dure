#include "zmap/ZMap.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <vector>

#include "util/Parallel.h"

namespace dure::zmap {

namespace {

// 격자 칸 수 상한. 메모리 과다 사용을 막는다.
constexpr double kMaxCells = 2.0e8;

// 격자점 경계 판정에 쓰는 허용 오차 (격자 간격 대비 비율)
constexpr double kIndexEps = 1e-9;

// 삼각형이 이보다 적으면 설계 Z-map을 스레드 하나로 만든다.
constexpr std::size_t kParallelMinTriangles = 20000;

// 설계 Z-map을 만들 때 스레드 하나에 돌아가는 줄 묶음의 수
constexpr std::size_t kBandsPerThread = 4;

} // namespace

ZMap makeStock(const geom::Aabb& designBounds, double cell, double allowance) {
    if (!designBounds.valid()) {
        throw std::invalid_argument("ZMap: design bounds are empty");
    }
    if (!(cell > 0.0)) {
        throw std::invalid_argument("ZMap: cell size must be positive");
    }
    const geom::Vec3 size = designBounds.size();
    // 양 끝 격자점이 경계 상자의 양 끝에 오도록 칸 수를 정한다.
    const double fx = std::ceil(size.x / cell - kIndexEps) + 1.0;
    const double fy = std::ceil(size.y / cell - kIndexEps) + 1.0;
    if (fx * fy > kMaxCells) {
        throw std::invalid_argument("ZMap: grid is too large; increase cell size");
    }
    return ZMap(designBounds.min.x, designBounds.min.y, cell,
                static_cast<int>(fx), static_cast<int>(fy),
                designBounds.max.z + allowance);
}

ZMap makeDesignMap(const geom::Mesh& mesh, const ZMap& grid, const util::Progress& progress) {
    ZMap design(grid.originX, grid.originY, grid.cell, grid.nx, grid.ny, ZMap::kNoZ);
    if (design.nx <= 0 || design.ny <= 0) return design;

    const std::size_t count = mesh.triangles.size();
    // 삼각형이 적으면 스레드를 만드는 시간이 더 크므로 나누지 않는다.
    const std::size_t threads = count < kParallelMinTriangles ? 1 : util::threadCount();

    // 1단계: 삼각형마다 걸치는 줄(iy)의 범위를 구해 둔다. 걸치는 줄이 없으면 first > last로 남긴다.
    // 2단계에서 스레드마다 모든 삼각형을 훑는데, 삼각형(72바이트) 대신 이 범위(8바이트)만 읽고
    // 걸러 낼 수 있어 메모리를 훨씬 덜 읽는다.
    struct Rows {
        std::int32_t first, last;
    };
    std::vector<Rows> rows(count);
    util::parallelFor(threads, [&](std::size_t part) {
        const std::size_t begin = part * count / threads, end = (part + 1) * count / threads;
        for (std::size_t i = begin; i < end; ++i) {
            const geom::Triangle& t = mesh.triangles[i];
            const double minY = (std::min)({ t.v[0].y, t.v[1].y, t.v[2].y });
            const double maxY = (std::max)({ t.v[0].y, t.v[1].y, t.v[2].y });
            // 격자를 크게 벗어난 값이 정수 변환에서 넘치지 않도록 먼저 실수 범위로 자른다.
            const double f0 = std::ceil((minY - design.originY) / design.cell - kIndexEps);
            const double f1 = std::floor((maxY - design.originY) / design.cell + kIndexEps);
            rows[i].first = static_cast<std::int32_t>((std::max)(f0, 0.0));
            rows[i].last = static_cast<std::int32_t>((std::min)(f1, static_cast<double>(design.ny - 1)));
            if (f0 > design.ny - 1 || f1 < 0.0) rows[i] = Rows{ 1, 0 };
        }
    });

    // 2단계: 격자의 줄을 여러 묶음으로 나누고, 스레드 하나가 묶음 하나씩 맡는다.
    // 각 스레드는 자기 묶음의 줄에만 쓰므로 잠금이 필요 없고, 칸마다 "가장 높은 Z"를 남기는 것이라
    // 삼각형을 어떤 순서로 처리해도 결과가 같다 (스레드 하나로 한 것과 같은 값이 나온다).
    // 삼각형이 몰린 묶음이 오래 걸리므로, 묶음을 스레드 수보다 잘게 나눠 먼저 끝난 스레드가 다음 것을 가져가게 한다.
    const std::size_t bands = threads == 1
        ? 1 : (std::min)(threads * kBandsPerThread, static_cast<std::size_t>(design.ny));
    // 진행 상황: 끝난 묶음의 수. 여러 스레드가 알리므로 한 번에 하나씩만 부르게 잠근다.
    std::mutex progressMutex;
    std::size_t bandsDone = 0;
    util::report(progress, 0.0);
    util::parallelFor(bands, [&](std::size_t band) {
        // 이 묶음이 맡는 줄: [row0, row1]
        const int row0 = static_cast<int>(band * static_cast<std::size_t>(design.ny) / bands);
        const int row1 = static_cast<int>((band + 1) * static_cast<std::size_t>(design.ny) / bands) - 1;

        for (std::size_t i = 0; i < count; ++i) {
            const int iy0 = (std::max)(row0, static_cast<int>(rows[i].first));
            const int iy1 = (std::min)(row1, static_cast<int>(rows[i].last));
            if (iy0 > iy1) continue; // 이 묶음에 걸치지 않는 삼각형

            const geom::Triangle& t = mesh.triangles[i];
            const geom::Vec3& a = t.v[0];
            const geom::Vec3& b = t.v[1];
            const geom::Vec3& c = t.v[2];

            // XY 평면에 투영한 넓이의 2배. 0이면 수직 삼각형이므로 건너뛴다.
            // (수직 벽의 윗변은 이웃한 삼각형이 덮는다.)
            const double area2 = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            if (std::fabs(area2) < 1e-12) continue;

            // 삼각형의 XY 경계 상자에 들어가는 격자점의 가로 범위
            const double minX = (std::min)({ a.x, b.x, c.x });
            const double maxX = (std::max)({ a.x, b.x, c.x });
            const int ix0 = (std::max)(0, static_cast<int>(std::ceil((minX - design.originX) / design.cell - kIndexEps)));
            const int ix1 = (std::min)(design.nx - 1, static_cast<int>(std::floor((maxX - design.originX) / design.cell + kIndexEps)));

            for (int iy = iy0; iy <= iy1; ++iy) {
                const double py = design.y(iy);
                for (int ix = ix0; ix <= ix1; ++ix) {
                    const double px = design.x(ix);
                    // 무게중심 좌표. 변 위의 점도 포함하도록 약간의 여유를 둔다.
                    const double w0 = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) / area2;
                    const double w1 = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) / area2;
                    const double w2 = 1.0 - w0 - w1;
                    if (w0 < -1e-9 || w1 < -1e-9 || w2 < -1e-9) continue;
                    const double pz = w0 * a.z + w1 * b.z + w2 * c.z;
                    double& cellZ = design.z[design.index(ix, iy)];
                    if (pz > cellZ) cellZ = pz;
                }
            }
        }
        if (progress) {
            // 그만두라는 답을 받으면 예외가 나가고, parallelFor가 남은 묶음을 건너뛴 뒤 다시 던진다.
            const std::lock_guard<std::mutex> lock(progressMutex);
            ++bandsDone;
            util::report(progress, static_cast<double>(bandsDone) / static_cast<double>(bands));
        }
    });
    return design;
}

} // namespace dure::zmap
