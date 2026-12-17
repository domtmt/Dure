#include "app/ResultView.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "util/Parallel.h"

namespace dure::viewer {

namespace {

// 화면에서 정점 간격이 이 픽셀 수를 넘지 않는 가장 거친 단계를 고른다.
// 단계는 2배씩 달라지므로 실제 간격은 이 값의 절반에서 이 값 사이가 된다 (0.75~1.5픽셀).
// 2.0으로 두면 색의 경계가 계단처럼 보였고, 1.0으로 두면 4K 화면에서 정점이 3,000만 개를 넘는다.
constexpr double kPixelsPerVertex = 1.5;

// 화면 밖으로 이만큼(화면 크기 대비) 나간 타일까지 미리 올려 둔다. 화면을 옮길 때 빈 타일이 덜 보인다.
constexpr double kViewMargin = 0.15;

Vertex makeVertex(double x, double y, double z, const geom::Vec3& n, const float color[4]) {
    Vertex v{};
    v.pos[0] = static_cast<float>(x);
    v.pos[1] = static_cast<float>(y);
    v.pos[2] = static_cast<float>(z);
    v.normal[0] = static_cast<float>(n.x);
    v.normal[1] = static_cast<float>(n.y);
    v.normal[2] = static_cast<float>(n.z);
    std::copy(color, color + 4, v.color);
    return v;
}

// a가 b보다 나쁜가. 분류의 순서(설계 없음 < 미절삭 < 공차 이내 < 미삭 < 과삭)가 CellClass의 값 순서와 같다.
bool worse(verify::CellClass clsA, float devA, verify::CellClass clsB, float devB) {
    if (clsA != clsB) return static_cast<int>(clsA) > static_cast<int>(clsB);
    return std::fabs(devA) > std::fabs(devB);
}

} // namespace

void ResultView::levelSize(const zmap::ZMap& cut, int level, int& nvx, int& nvy, int& ntx, int& nty) {
    // 정점은 step칸마다 하나씩 두고, 마지막 정점은 격자의 끝에 맞춘다 (형상의 크기가 단계마다 달라지지 않게).
    const int step = 1 << level;
    nvx = (cut.nx - 1 + step - 1) / step + 1;
    nvy = (cut.ny - 1 + step - 1) / step + 1;
    ntx = (std::max)(1, (nvx - 1 + kTileCells - 1) / kTileCells);
    nty = (std::max)(1, (nvy - 1 + kTileCells - 1) / kTileCells);
}

ResultView::Prepared ResultView::prepare(const zmap::ZMap& cut, const verify::DeviationMap& dev,
                                         double bottomZ) {
    Prepared p;
    p.bottomZ = bottomZ;
    if (cut.nx < 2 || cut.ny < 2) return p;

    // 색의 진하기 기준과 높이 범위
    p.minZ = p.maxZ = cut.z.front();
    for (std::size_t i = 0; i < cut.z.size(); ++i) {
        if (dev.cls[i] == verify::CellClass::Excess) p.maxExcess = (std::max)(p.maxExcess, dev.deviation[i]);
        if (dev.cls[i] == verify::CellClass::Gouge) p.maxGouge = (std::max)(p.maxGouge, -dev.deviation[i]);
        p.minZ = (std::min)(p.minZ, cut.z[i]);
        p.maxZ = (std::max)(p.maxZ, cut.z[i]);
    }
    p.minZ = (std::min)(p.minZ, bottomZ);

    // 기본 단계: 전체 정점 수가 한도 이하가 되는 가장 정밀한 단계
    for (;; ++p.baseLevel) {
        int nvx, nvy, ntx, nty;
        levelSize(cut, p.baseLevel, nvx, nvy, ntx, nty);
        if (static_cast<std::size_t>(nvx) * static_cast<std::size_t>(nvy) <= kBaseVertexLimit) break;
    }

    // 단계 1부터 기본 단계까지, 아래 단계의 2 x 2칸에서 가장 나쁜 것을 골라 올린다.
    for (int level = 1; level <= p.baseLevel; ++level) {
        const DeviationLevel* below = level > 1 ? &p.levels.back() : nullptr;
        const int bnx = below ? below->nx : dev.nx, bny = below ? below->ny : dev.ny;
        DeviationLevel cur;
        cur.nx = (bnx + 1) / 2;
        cur.ny = (bny + 1) / 2;
        cur.deviation.resize(static_cast<std::size_t>(cur.nx) * cur.ny);
        cur.cls.resize(cur.deviation.size());
        util::parallelFor(static_cast<std::size_t>(cur.ny), [&](std::size_t row) {
            const int y = static_cast<int>(row);
            for (int x = 0; x < cur.nx; ++x) {
                verify::CellClass bestCls = verify::CellClass::NoData;
                float bestDev = 0.0f;
                for (int dy = 0; dy < 2; ++dy) {
                    for (int dx = 0; dx < 2; ++dx) {
                        const int sx = 2 * x + dx, sy = 2 * y + dy;
                        if (sx >= bnx || sy >= bny) continue;
                        const std::size_t i = static_cast<std::size_t>(sy) * bnx + sx;
                        const verify::CellClass c = below ? below->cls[i] : dev.cls[i];
                        const float d = below ? below->deviation[i] : static_cast<float>(dev.deviation[i]);
                        if ((dx == 0 && dy == 0) || worse(c, d, bestCls, bestDev)) {
                            bestCls = c;
                            bestDev = d;
                        }
                    }
                }
                const std::size_t o = row * cur.nx + x;
                cur.cls[o] = bestCls;
                cur.deviation[o] = bestDev;
            }
        });
        p.levels.push_back(std::move(cur));
    }

    // 기본 단계의 타일을 모두 만든다.
    int nvx, nvy, ntx, nty;
    levelSize(cut, p.baseLevel, nvx, nvy, ntx, nty);
    p.baseTiles.resize(static_cast<std::size_t>(ntx) * nty);
    util::parallelFor(p.baseTiles.size(), [&](std::size_t i) {
        p.baseTiles[i] = buildTile(cut, dev, p, p.baseLevel, static_cast<int>(i % ntx), static_cast<int>(i / ntx));
    });
    return p;
}

MeshData ResultView::buildTile(const zmap::ZMap& cut, const verify::DeviationMap& dev, const Prepared& p,
                               int level, int tx, int ty) {
    const int step = 1 << level;
    int nvx, nvy, ntx, nty;
    levelSize(cut, level, nvx, nvy, ntx, nty);

    // 이 타일이 맡는 정점 번호 범위 (양 끝 포함). 이웃 타일과 경계의 정점 한 줄을 함께 가진다.
    const int i0 = tx * kTileCells, i1 = (std::min)(i0 + kTileCells, nvx - 1);
    const int j0 = ty * kTileCells, j1 = (std::min)(j0 + kTileCells, nvy - 1);
    const int w = i1 - i0 + 1, h = j1 - j0 + 1;
    // 정점 번호 → 격자점 번호. 마지막 정점은 격자의 끝이다.
    const auto cellX = [&](int i) { return (std::min)(i * step, cut.nx - 1); };
    const auto cellY = [&](int j) { return (std::min)(j * step, cut.ny - 1); };

    const DeviationLevel* summary = level > 0 ? &p.levels[level - 1] : nullptr;

    MeshData data;
    data.vertices.reserve(static_cast<std::size_t>(w) * h + 8 * static_cast<std::size_t>(w + h));
    for (int j = j0; j <= j1; ++j) {
        const int cy = cellY(j);
        for (int i = i0; i <= i1; ++i) {
            const int cx = cellX(i);
            // 법선은 정점 간격만큼 떨어진 이웃 격자점과의 높이 차로 구한다.
            const int x0 = (std::max)(cx - step, 0), x1 = (std::min)(cx + step, cut.nx - 1);
            const int y0 = (std::max)(cy - step, 0), y1 = (std::min)(cy + step, cut.ny - 1);
            const double dzdx = (cut.z[cut.index(x1, cy)] - cut.z[cut.index(x0, cy)]) / ((x1 - x0) * cut.cell);
            const double dzdy = (cut.z[cut.index(cx, y1)] - cut.z[cut.index(cx, y0)]) / ((y1 - y0) * cut.cell);
            geom::Vec3 n(-dzdx, -dzdy, 1.0);
            n = n * (1.0 / geom::length(n));

            // 색: 단계 0은 그 격자점의 편차, 그 위 단계는 이 정점에서 시작하는 step x step칸 중 가장 나쁜 것
            double deviation;
            verify::CellClass cls;
            if (summary) {
                const std::size_t s = static_cast<std::size_t>((std::min)(j, summary->ny - 1)) * summary->nx +
                                      (std::min)(i, summary->nx - 1);
                deviation = summary->deviation[s];
                cls = summary->cls[s];
            } else {
                deviation = dev.deviation[cut.index(cx, cy)];
                cls = dev.cls[cut.index(cx, cy)];
            }
            float color[4];
            deviationColor(deviation, cls, p.maxExcess, p.maxGouge, color);
            data.vertices.push_back(makeVertex(cut.x(cx), cut.y(cy), cut.z[cut.index(cx, cy)], n, color));
        }
    }

    // 정점 네 개 사이마다 삼각형 두 개
    data.indices.reserve(static_cast<std::size_t>(w - 1) * (h - 1) * 6 + 12 * static_cast<std::size_t>(w + h));
    for (int j = 0; j + 1 < h; ++j) {
        for (int i = 0; i + 1 < w; ++i) {
            const std::uint32_t a = static_cast<std::uint32_t>(j * w + i);
            const std::uint32_t b = a + 1;
            const std::uint32_t c = a + static_cast<std::uint32_t>(w) + 1;
            const std::uint32_t d = a + static_cast<std::uint32_t>(w);
            data.indices.insert(data.indices.end(), { a, b, c, a, c, d });
        }
    }

    // 격자의 둘레에 닿는 변에는 bottomZ까지 내려가는 회색 옆면을 붙여 덩어리로 보이게 한다.
    static const float kSide[4] = { 0.62f, 0.64f, 0.67f, 1.0f };
    const auto wall = [&](int ai, int aj, int bi, int bj, const geom::Vec3& normal) {
        const int ax = cellX(ai), ay = cellY(aj), bx = cellX(bi), by = cellY(bj);
        const double az = cut.z[cut.index(ax, ay)], bz = cut.z[cut.index(bx, by)];
        const std::uint32_t base = static_cast<std::uint32_t>(data.vertices.size());
        data.vertices.push_back(makeVertex(cut.x(ax), cut.y(ay), az, normal, kSide));
        data.vertices.push_back(makeVertex(cut.x(bx), cut.y(by), bz, normal, kSide));
        data.vertices.push_back(makeVertex(cut.x(bx), cut.y(by), p.bottomZ, normal, kSide));
        data.vertices.push_back(makeVertex(cut.x(ax), cut.y(ay), p.bottomZ, normal, kSide));
        data.indices.insert(data.indices.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
    };
    for (int i = i0; i < i1; ++i) {
        if (j0 == 0) wall(i, 0, i + 1, 0, geom::Vec3(0, -1, 0));
        if (j1 == nvy - 1) wall(i, j1, i + 1, j1, geom::Vec3(0, 1, 0));
    }
    for (int j = j0; j < j1; ++j) {
        if (i0 == 0) wall(0, j, 0, j + 1, geom::Vec3(-1, 0, 0));
        if (i1 == nvx - 1) wall(i1, j, i1, j + 1, geom::Vec3(1, 0, 0));
    }
    return data;
}

ResultView::ResultView(Renderer& renderer, const zmap::ZMap& cut, const verify::DeviationMap& dev,
                       Prepared&& prepared)
    : renderer_(renderer), cut_(cut), dev_(dev), data_(std::move(prepared)) {
    if (data_.baseTiles.empty()) return; // 그릴 것이 없는 격자

    levels_.resize(static_cast<std::size_t>(data_.baseLevel) + 1);
    for (int k = 0; k <= data_.baseLevel; ++k) {
        Level& level = levels_[k];
        levelSize(cut_, k, level.nvx, level.nvy, level.ntx, level.nty);
        level.tiles.resize(static_cast<std::size_t>(level.ntx) * level.nty);
    }

    // 기본 단계는 모두 올려 두고 끝까지 내리지 않는다.
    Level& base = levels_.back();
    for (std::size_t i = 0; i < base.tiles.size(); ++i) {
        const MeshData& m = data_.baseTiles[i];
        base.tiles[i].meshId = renderer_.createMesh(m.vertices, m.indices, false);
        base.tiles[i].vertices = m.vertices.size();
    }
    data_.baseTiles = {}; // GPU로 올렸으므로 CPU 쪽 사본은 버린다
    shownLevel_ = data_.baseLevel;
}

ResultView::~ResultView() {
    for (Level& level : levels_) {
        for (Tile& tile : level.tiles) renderer_.destroyMesh(tile.meshId);
    }
}

void ResultView::visibleTiles(const Camera& camera, int w, int h, int levelIndex, std::vector<int>& out) const {
    out.clear();
    const Level& level = levels_[levelIndex];
    const int step = 1 << levelIndex;
    const double marginX = w * kViewMargin, marginY = h * kViewMargin;
    for (int ty = 0; ty < level.nty; ++ty) {
        for (int tx = 0; tx < level.ntx; ++tx) {
            // 타일이 차지하는 상자의 여덟 꼭짓점을 화면에 투영해, 그 범위가 화면에 걸치는지 본다.
            // 평행 투영이라 상자의 투영은 꼭짓점들의 투영 범위 안에 들어온다.
            const int i1 = (std::min)((tx + 1) * kTileCells, level.nvx - 1);
            const int j1 = (std::min)((ty + 1) * kTileCells, level.nvy - 1);
            const double xs[2] = { cut_.x(tx * kTileCells * step), cut_.x((std::min)(i1 * step, cut_.nx - 1)) };
            const double ys[2] = { cut_.y(ty * kTileCells * step), cut_.y((std::min)(j1 * step, cut_.ny - 1)) };
            const double zs[2] = { data_.minZ, data_.maxZ };
            double minX = 1e300, maxX = -1e300, minY = 1e300, maxY = -1e300;
            for (int c = 0; c < 8; ++c) {
                double px = 0.0, py = 0.0;
                camera.project(geom::Vec3(xs[c & 1], ys[(c >> 1) & 1], zs[(c >> 2) & 1]), w, h, px, py);
                minX = (std::min)(minX, px);
                maxX = (std::max)(maxX, px);
                minY = (std::min)(minY, py);
                maxY = (std::max)(maxY, py);
            }
            if (maxX < -marginX || minX > w + marginX || maxY < -marginY || minY > h + marginY) continue;
            out.push_back(ty * level.ntx + tx);
        }
    }
}

void ResultView::select(const Camera& camera, int w, int h, std::vector<int>& out) {
    if (levels_.empty() || w <= 0 || h <= 0) return;
    ++frame_;

    // 확대율에 맞는 단계: 정점 간격(2^k칸)이 화면에서 kPixelsPerVertex픽셀을 넘지 않는 가장 거친 단계
    const double mmPerPixel = camera.viewHeight / h;
    const double cellsPerVertex = kPixelsPerVertex * mmPerPixel / cut_.cell;
    int target = 0;
    while (target < data_.baseLevel && (2 << target) <= cellsPerVertex) ++target;

    // 그 단계에서 화면에 보이는 타일 중 아직 없는 것을 몇 개 만들어 올린다.
    if (target < data_.baseLevel) {
        visibleTiles(camera, w, h, target, scratch_);
        Level& level = levels_[target];
        int loads = 0;
        for (const int index : scratch_) {
            Tile& tile = level.tiles[index];
            tile.lastUsed = frame_; // 곧 쓸 타일이므로 내리지 않게 표시한다
            if (tile.meshId >= 0 || loads >= kLoadsPerFrame) continue;
            const MeshData m = buildTile(cut_, dev_, data_, target, index % level.ntx, index / level.ntx);
            tile.meshId = renderer_.createMesh(m.vertices, m.indices, false);
            tile.vertices = m.vertices.size();
            cachedVertices_ += tile.vertices;
            ++loads;
        }
        if (loads > 0) evict();
    }

    // 보이는 타일이 모두 올라와 있는 단계 중 가장 정밀한 것을 그린다. 기본 단계는 항상 모두 있다.
    // (단계를 섞어 그리지 않는다. 섞으면 정밀한 타일과 거친 타일의 경계에 틈이 보인다.)
    for (int k = target; k <= data_.baseLevel; ++k) {
        visibleTiles(camera, w, h, k, scratch_);
        Level& level = levels_[k];
        const bool ready = std::all_of(scratch_.begin(), scratch_.end(),
                                       [&level](int index) { return level.tiles[index].meshId >= 0; });
        if (!ready) continue;
        for (const int index : scratch_) {
            level.tiles[index].lastUsed = frame_;
            out.push_back(level.tiles[index].meshId);
        }
        shownLevel_ = k;
        return;
    }
}

void ResultView::evict() {
    while (cachedVertices_ > kCacheVertexLimit) {
        // 이번 프레임에 쓰지 않은 정밀 타일 중 가장 오래된 것을 찾는다.
        Tile* oldest = nullptr;
        for (int k = 0; k < data_.baseLevel; ++k) {
            for (Tile& tile : levels_[k].tiles) {
                if (tile.meshId < 0 || tile.lastUsed == frame_) continue;
                if (!oldest || tile.lastUsed < oldest->lastUsed) oldest = &tile;
            }
        }
        if (!oldest) return; // 남은 것은 모두 지금 쓰는 타일이다
        renderer_.destroyMesh(oldest->meshId);
        cachedVertices_ -= oldest->vertices;
        *oldest = Tile{};
    }
}

} // namespace dure::viewer
