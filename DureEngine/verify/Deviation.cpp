#include "verify/Deviation.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace dure::verify {

DeviationMap computeDeviation(const zmap::ZMap& cut, const zmap::ZMap& design, double tolerance) {
    if (!cut.sameGrid(design)) {
        throw std::invalid_argument("computeDeviation: grids do not match");
    }
    if (tolerance < 0.0) {
        throw std::invalid_argument("computeDeviation: tolerance must not be negative");
    }

    DeviationMap dev;
    dev.nx = cut.nx;
    dev.ny = cut.ny;
    dev.tolerance = tolerance;
    dev.deviation.assign(cut.z.size(), 0.0);
    dev.cls.assign(cut.z.size(), CellClass::NoData);

    const bool hasLines = cut.line.size() == cut.z.size(); // 줄 번호가 없는 Z-map은 모두 절삭된 것으로 본다
    for (std::size_t i = 0; i < cut.z.size(); ++i) {
        if (design.z[i] == zmap::ZMap::kNoZ) {
            ++dev.noDataCount;
            continue;
        }
        const double d = cut.z[i] - design.z[i];
        dev.deviation[i] = d;
        if (hasLines && cut.line[i] == 0) {
            // 공구가 지나지 않은 칸: 소재가 그대로 남아 있을 뿐, 이 프로그램이 덜 깎은 것이 아니다.
            dev.cls[i] = CellClass::Uncut;
            ++dev.uncutCount;
        } else if (d > tolerance) {
            dev.cls[i] = CellClass::Excess;
            ++dev.excessCount;
        } else if (d < -tolerance) {
            dev.cls[i] = CellClass::Gouge;
            ++dev.gougeCount;
        } else {
            dev.cls[i] = CellClass::InTolerance;
            ++dev.inToleranceCount;
        }
    }
    return dev;
}

std::vector<Region> findRegions(const DeviationMap& dev, const zmap::ZMap& cut, CellClass cls) {
    if (dev.nx != cut.nx || dev.ny != cut.ny) {
        throw std::invalid_argument("findRegions: grids do not match");
    }

    std::vector<Region> regions;
    std::vector<std::uint8_t> visited(dev.cls.size(), 0);
    std::vector<std::size_t> stack;
    const std::size_t nx = static_cast<std::size_t>(dev.nx);

    for (std::size_t seed = 0; seed < dev.cls.size(); ++seed) {
        if (visited[seed] || dev.cls[seed] != cls) continue;

        // 시작 칸에서 8방향으로 번져 가며 같은 분류의 칸을 모은다.
        Region region;
        std::size_t worst = seed;
        visited[seed] = 1;
        stack.push_back(seed);
        while (!stack.empty()) {
            const std::size_t i = stack.back();
            stack.pop_back();
            ++region.cellCount;
            if (std::fabs(dev.deviation[i]) > std::fabs(dev.deviation[worst])) worst = i;

            const int ix = static_cast<int>(i % nx);
            const int iy = static_cast<int>(i / nx);
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    const int jx = ix + dx;
                    const int jy = iy + dy;
                    if (jx < 0 || jy < 0 || jx >= dev.nx || jy >= dev.ny) continue;
                    const std::size_t j = cut.index(jx, jy);
                    if (visited[j] || dev.cls[j] != cls) continue;
                    visited[j] = 1;
                    stack.push_back(j);
                }
            }
        }

        region.x = cut.x(static_cast<int>(worst % nx));
        region.y = cut.y(static_cast<int>(worst / nx));
        region.z = cut.z[worst];
        region.deviation = dev.deviation[worst];
        region.line = cut.line[worst];
        regions.push_back(region);
    }

    std::sort(regions.begin(), regions.end(), [](const Region& a, const Region& b) {
        return std::fabs(a.deviation) > std::fabs(b.deviation);
    });
    return regions;
}

} // namespace dure::verify
