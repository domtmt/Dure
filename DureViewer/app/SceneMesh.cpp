#include "app/SceneMesh.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "util/Parallel.h"

namespace dure::viewer {

namespace {

Vertex makeVertex(const geom::Vec3& p, const geom::Vec3& n, const float color[4]) {
    Vertex v{};
    v.pos[0] = static_cast<float>(p.x);
    v.pos[1] = static_cast<float>(p.y);
    v.pos[2] = static_cast<float>(p.z);
    v.normal[0] = static_cast<float>(n.x);
    v.normal[1] = static_cast<float>(n.y);
    v.normal[2] = static_cast<float>(n.z);
    v.color[0] = color[0];
    v.color[1] = color[1];
    v.color[2] = color[2];
    v.color[3] = color[3];
    return v;
}

// 두 색을 t(0~1) 비율로 섞는다.
void mix(const float a[3], const float b[3], double t, float out[4]) {
    const float f = static_cast<float>(std::clamp(t, 0.0, 1.0));
    out[0] = a[0] + (b[0] - a[0]) * f;
    out[1] = a[1] + (b[1] - a[1]) * f;
    out[2] = a[2] + (b[2] - a[2]) * f;
    out[3] = 1.0f;
}

} // namespace

void deviationColor(double deviation, verify::CellClass cls, double maxExcess, double maxGouge,
                    float outColor[4]) {
    static const float kInTolerance[3] = { 0.45f, 0.75f, 0.45f }; // 녹색
    static const float kExcessLow[3] = { 0.55f, 0.75f, 0.95f };   // 옅은 파랑
    static const float kExcessHigh[3] = { 0.05f, 0.20f, 0.85f };  // 진한 파랑
    static const float kGougeLow[3] = { 1.00f, 0.70f, 0.30f };    // 주황
    static const float kGougeHigh[3] = { 0.90f, 0.05f, 0.05f };   // 진한 빨강
    static const float kNoData[3] = { 0.50f, 0.50f, 0.50f }; // 회색: 설계 없음, 미절삭(공구가 지나지 않은 곳)

    switch (cls) {
    case verify::CellClass::Excess:
        mix(kExcessLow, kExcessHigh, maxExcess > 0.0 ? deviation / maxExcess : 1.0, outColor);
        break;
    case verify::CellClass::Gouge:
        mix(kGougeLow, kGougeHigh, maxGouge > 0.0 ? -deviation / maxGouge : 1.0, outColor);
        break;
    case verify::CellClass::InTolerance:
        mix(kInTolerance, kInTolerance, 0.0, outColor);
        break;
    default:
        mix(kNoData, kNoData, 0.0, outColor);
        break;
    }
}

MeshData buildDesignMesh(const geom::Mesh& mesh, const util::Progress& progress) {
    static const float kGray[4] = { 0.70f, 0.72f, 0.75f, 1.0f };
    const geom::Vec3 none; // 법선은 그릴 때 삼각형에서 구한다
    MeshData data;
    data.indices.reserve(mesh.triangles.size() * 3);
    data.vertices.reserve(mesh.triangles.size() / 2 + 16);

    // 위치(float 세 개의 비트)가 같은 꼭짓점을 찾는 해시 표. 칸에는 정점 번호 + 1이 들어 있고 0이면 빈칸이다.
    // 충돌하면 다음 칸을 본다. 절반 넘게 차면 두 배로 늘린다.
    std::vector<std::uint32_t> table(1024, 0);
    const auto slotOf = [](const float p[3], std::size_t mask) {
        std::uint32_t bits[3];
        std::memcpy(bits, p, sizeof(bits));
        std::uint64_t h = bits[0] * 0x9E3779B185EBCA87ull;
        h = (h ^ (h >> 29)) + bits[1] * 0xC2B2AE3D27D4EB4Full;
        h = (h ^ (h >> 31)) + bits[2] * 0x165667B19E3779F9ull;
        h ^= h >> 32;
        return static_cast<std::size_t>(h) & mask;
    };
    const auto samePosition = [](const float a[3], const float b[3]) {
        return std::memcmp(a, b, sizeof(float) * 3) == 0;
    };

    const std::size_t count = mesh.triangles.size();
    for (std::size_t n = 0; n < count; ++n) {
        const geom::Triangle& t = mesh.triangles[n];
        // 65536개마다 진행 상황을 알린다.
        if (n % 65536 == 0) util::report(progress, static_cast<double>(n) / static_cast<double>(count));
        for (int k = 0; k < 3; ++k) {
            if ((data.vertices.size() + 1) * 2 > table.size()) {
                // 표를 늘리고 지금까지의 정점을 다시 넣는다.
                std::vector<std::uint32_t> bigger(table.size() * 2, 0);
                const std::size_t mask = bigger.size() - 1;
                for (std::size_t i = 0; i < data.vertices.size(); ++i) {
                    std::size_t slot = slotOf(data.vertices[i].pos, mask);
                    while (bigger[slot] != 0) slot = (slot + 1) & mask;
                    bigger[slot] = static_cast<std::uint32_t>(i + 1);
                }
                table.swap(bigger);
            }
            const Vertex v = makeVertex(t.v[k], none, kGray);
            const std::size_t mask = table.size() - 1;
            std::size_t slot = slotOf(v.pos, mask);
            while (table[slot] != 0 && !samePosition(data.vertices[table[slot] - 1].pos, v.pos)) {
                slot = (slot + 1) & mask;
            }
            if (table[slot] == 0) {
                data.vertices.push_back(v);
                table[slot] = static_cast<std::uint32_t>(data.vertices.size());
            }
            data.indices.push_back(table[slot] - 1);
        }
    }
    data.vertices.shrink_to_fit();
    return data;
}

MeshData buildToolpath(const nc::NcProgram& program, const float cutColor[4], const float rapidColor[4]) {
    const geom::Vec3 none; // 법선 0: 조명 없이 색 그대로
    MeshData data;
    data.vertices.reserve(program.segments.size() * 2);
    for (const nc::Segment& seg : program.segments) {
        const float* color = seg.type == nc::MoveType::Rapid ? rapidColor : cutColor;
        data.vertices.push_back(makeVertex(seg.start, none, color));
        data.vertices.push_back(makeVertex(seg.end, none, color));
    }
    return data;
}

namespace {

// 색 지도의 한 단계를 만들기 위한 편차 요약 (칸마다 대표 편차와 분류)
struct MapLevel {
    int nx = 0, ny = 0;
    std::vector<float> deviation;
    std::vector<verify::CellClass> cls;
};

// 나쁜 정도: 과삭 > 미삭 > 공차 이내 > 값 없음(설계 없음, 미절삭)
int badness(verify::CellClass cls) {
    switch (cls) {
    case verify::CellClass::Gouge:       return 3;
    case verify::CellClass::Excess:      return 2;
    case verify::CellClass::InTolerance: return 1;
    default:                             return 0;
    }
}

// 2 x 2칸씩 묶어 절반 크기로 줄인다. 칸 수가 홀수이면 남는 한 줄은 마지막 칸에 함께 묶는다.
// Deviation은 double(원래 편차) 또는 float(이미 줄인 단계)이다.
template <typename Deviation>
MapLevel reduceLevel(int nx, int ny, const Deviation* deviation, const verify::CellClass* cls) {
    MapLevel out;
    out.nx = (std::max)(1, nx / 2);
    out.ny = (std::max)(1, ny / 2);
    out.deviation.resize(static_cast<std::size_t>(out.nx) * out.ny);
    out.cls.resize(out.deviation.size());
    util::parallelFor(static_cast<std::size_t>(out.ny), [&](std::size_t row) {
        const int j = static_cast<int>(row);
        const int y0 = j * 2, y1 = (j == out.ny - 1) ? ny : y0 + 2;
        for (int i = 0; i < out.nx; ++i) {
            const int x0 = i * 2, x1 = (i == out.nx - 1) ? nx : x0 + 2;
            verify::CellClass worst = verify::CellClass::NoData;
            float worstDeviation = 0.0f;
            for (int y = y0; y < y1; ++y) {
                for (int x = x0; x < x1; ++x) {
                    const std::size_t k = static_cast<std::size_t>(y) * nx + x;
                    const float d = static_cast<float>(deviation[k]);
                    if (badness(cls[k]) > badness(worst) ||
                        (cls[k] == worst && std::fabs(d) > std::fabs(worstDeviation))) {
                        worst = cls[k];
                        worstDeviation = d;
                    }
                }
            }
            const std::size_t k = row * out.nx + i;
            out.cls[k] = worst;
            out.deviation[k] = worstDeviation;
        }
    });
    return out;
}

// 칸마다 편차 색을 RGBA 4바이트로 적는다. 값 없는 칸은 0으로 둔다(알파 0).
template <typename Deviation>
std::vector<std::uint8_t> colorLevel(int nx, int ny, const Deviation* deviation, const verify::CellClass* cls,
                                     double maxExcess, double maxGouge) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(nx) * ny * 4, 0);
    util::parallelFor(static_cast<std::size_t>(ny), [&](std::size_t row) {
        for (int i = 0; i < nx; ++i) {
            const std::size_t k = row * nx + i;
            // 설계가 없는 칸과 공구가 지나지 않은 칸은 비워 둔다: 형상의 원래 색(회색)이 보인다.
            if (cls[k] == verify::CellClass::NoData || cls[k] == verify::CellClass::Uncut) continue;
            float color[4];
            deviationColor(static_cast<double>(deviation[k]), cls[k], maxExcess, maxGouge, color);
            for (int c = 0; c < 3; ++c) {
                out[k * 4 + c] = static_cast<std::uint8_t>(std::lround(std::clamp(color[c], 0.0f, 1.0f) * 255.0f));
            }
            out[k * 4 + 3] = 255;
        }
    });
    return out;
}

} // namespace

ColorMap buildDeviationColorMap(const verify::DeviationMap& dev, const zmap::ZMap& cut, double maxExcess,
                                double maxGouge, int maxSize) {
    ColorMap map;
    // 격자점이 칸의 가운데이므로, 덮는 범위는 첫 격자점에서 반 칸 바깥부터다.
    map.minX = cut.originX - cut.cell * 0.5;
    map.minY = cut.originY - cut.cell * 0.5;
    map.sizeX = cut.nx * cut.cell;
    map.sizeY = cut.ny * cut.cell;
    if (dev.nx <= 0 || dev.ny <= 0) return map;

    // 단계 0: 텍스처 크기 한도 안이면 원래 편차를 그대로 쓴다. 넘으면 한도 안에 들어올 때까지 먼저 줄인다.
    MapLevel level; // 지금 단계의 요약 (원래 편차를 쓰는 동안은 비어 있다)
    if (dev.nx <= maxSize && dev.ny <= maxSize) {
        map.nx = dev.nx;
        map.ny = dev.ny;
        map.levels.push_back(colorLevel(dev.nx, dev.ny, dev.deviation.data(), dev.cls.data(), maxExcess, maxGouge));
        level = reduceLevel(dev.nx, dev.ny, dev.deviation.data(), dev.cls.data());
    } else {
        level = reduceLevel(dev.nx, dev.ny, dev.deviation.data(), dev.cls.data());
        while (level.nx > maxSize || level.ny > maxSize) {
            level = reduceLevel(level.nx, level.ny, level.deviation.data(), level.cls.data());
        }
        map.nx = level.nx;
        map.ny = level.ny;
        map.levels.push_back(colorLevel(level.nx, level.ny, level.deviation.data(), level.cls.data(),
                                        maxExcess, maxGouge));
        level = reduceLevel(level.nx, level.ny, level.deviation.data(), level.cls.data());
    }
    // 나머지 단계: 한 칸이 될 때까지 절반씩 줄인다. level은 항상 "다음에 넣을 단계"다.
    while (map.levels.size() < 32) {
        const int k = static_cast<int>(map.levels.size());
        if ((map.nx >> k) == 0 && (map.ny >> k) == 0) break;
        map.levels.push_back(colorLevel(level.nx, level.ny, level.deviation.data(), level.cls.data(),
                                        maxExcess, maxGouge));
        if (level.nx == 1 && level.ny == 1) break;
        level = reduceLevel(level.nx, level.ny, level.deviation.data(), level.cls.data());
    }
    return map;
}

} // namespace dure::viewer
