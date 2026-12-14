#include "app/SceneMesh.h"

#include <algorithm>
#include <cmath>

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
    static const float kNoData[3] = { 0.50f, 0.50f, 0.50f };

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

MeshData buildDesignMesh(const geom::Mesh& mesh) {
    static const float kGray[4] = { 0.70f, 0.72f, 0.75f, 1.0f };
    MeshData data;
    data.vertices.reserve(mesh.triangles.size() * 3);
    for (const geom::Triangle& t : mesh.triangles) {
        geom::Vec3 n = geom::cross(t.v[1] - t.v[0], t.v[2] - t.v[0]);
        const double len = geom::length(n);
        n = len > 0.0 ? n * (1.0 / len) : geom::Vec3(0, 0, 1);
        for (int k = 0; k < 3; ++k) data.vertices.push_back(makeVertex(t.v[k], n, kGray));
    }
    return data;
}

MeshData buildDeviationMesh(const zmap::ZMap& cut, const verify::DeviationMap& dev, double bottomZ) {
    MeshData data;
    if (cut.nx < 2 || cut.ny < 2) return data;

    // 색의 진하기 기준이 되는 최대 미삭과 최대 과삭
    double maxExcess = 0.0, maxGouge = 0.0;
    for (std::size_t i = 0; i < dev.deviation.size(); ++i) {
        if (dev.cls[i] == verify::CellClass::Excess) maxExcess = (std::max)(maxExcess, dev.deviation[i]);
        if (dev.cls[i] == verify::CellClass::Gouge) maxGouge = (std::max)(maxGouge, -dev.deviation[i]);
    }

    // 격자점마다 정점 하나. 법선은 이웃 격자점과의 높이 차로 구한다.
    data.vertices.reserve(cut.z.size());
    for (int iy = 0; iy < cut.ny; ++iy) {
        for (int ix = 0; ix < cut.nx; ++ix) {
            const std::size_t i = cut.index(ix, iy);
            const int x0 = (std::max)(ix - 1, 0), x1 = (std::min)(ix + 1, cut.nx - 1);
            const int y0 = (std::max)(iy - 1, 0), y1 = (std::min)(iy + 1, cut.ny - 1);
            const double dzdx = (cut.z[cut.index(x1, iy)] - cut.z[cut.index(x0, iy)]) / ((x1 - x0) * cut.cell);
            const double dzdy = (cut.z[cut.index(ix, y1)] - cut.z[cut.index(ix, y0)]) / ((y1 - y0) * cut.cell);
            geom::Vec3 n(-dzdx, -dzdy, 1.0);
            n = n * (1.0 / geom::length(n));

            float color[4];
            deviationColor(dev.deviation[i], dev.cls[i], maxExcess, maxGouge, color);
            data.vertices.push_back(makeVertex(geom::Vec3(cut.x(ix), cut.y(iy), cut.z[i]), n, color));
        }
    }

    // 격자 칸마다 삼각형 두 개
    data.indices.reserve(static_cast<std::size_t>(cut.nx - 1) * (cut.ny - 1) * 6);
    for (int iy = 0; iy + 1 < cut.ny; ++iy) {
        for (int ix = 0; ix + 1 < cut.nx; ++ix) {
            const std::uint32_t a = static_cast<std::uint32_t>(cut.index(ix, iy));
            const std::uint32_t b = static_cast<std::uint32_t>(cut.index(ix + 1, iy));
            const std::uint32_t c = static_cast<std::uint32_t>(cut.index(ix + 1, iy + 1));
            const std::uint32_t d = static_cast<std::uint32_t>(cut.index(ix, iy + 1));
            data.indices.insert(data.indices.end(), { a, b, c, a, c, d });
        }
    }

    // 둘레의 옆면: 이웃한 두 격자점에서 bottomZ까지 내려가는 사각형
    static const float kSide[4] = { 0.62f, 0.64f, 0.67f, 1.0f };
    const auto wall = [&](int ax, int ay, int bx, int by, const geom::Vec3& normal) {
        const geom::Vec3 a(cut.x(ax), cut.y(ay), cut.z[cut.index(ax, ay)]);
        const geom::Vec3 b(cut.x(bx), cut.y(by), cut.z[cut.index(bx, by)]);
        const std::uint32_t base = static_cast<std::uint32_t>(data.vertices.size());
        data.vertices.push_back(makeVertex(a, normal, kSide));
        data.vertices.push_back(makeVertex(b, normal, kSide));
        data.vertices.push_back(makeVertex(geom::Vec3(b.x, b.y, bottomZ), normal, kSide));
        data.vertices.push_back(makeVertex(geom::Vec3(a.x, a.y, bottomZ), normal, kSide));
        data.indices.insert(data.indices.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
    };
    for (int ix = 0; ix + 1 < cut.nx; ++ix) {
        wall(ix, 0, ix + 1, 0, geom::Vec3(0, -1, 0));
        wall(ix, cut.ny - 1, ix + 1, cut.ny - 1, geom::Vec3(0, 1, 0));
    }
    for (int iy = 0; iy + 1 < cut.ny; ++iy) {
        wall(0, iy, 0, iy + 1, geom::Vec3(-1, 0, 0));
        wall(cut.nx - 1, iy, cut.nx - 1, iy + 1, geom::Vec3(1, 0, 0));
    }
    return data;
}

MeshData buildAxes(double length) {
    static const float kRed[4] = { 0.95f, 0.25f, 0.25f, 1.0f };
    static const float kGreen[4] = { 0.25f, 0.85f, 0.25f, 1.0f };
    static const float kBlue[4] = { 0.35f, 0.50f, 1.00f, 1.0f };
    const geom::Vec3 origin, none;
    MeshData data;
    data.vertices = {
        makeVertex(origin, none, kRed), makeVertex(geom::Vec3(length, 0, 0), none, kRed),
        makeVertex(origin, none, kGreen), makeVertex(geom::Vec3(0, length, 0), none, kGreen),
        makeVertex(origin, none, kBlue), makeVertex(geom::Vec3(0, 0, length), none, kBlue),
    };
    return data;
}

} // namespace dure::viewer
