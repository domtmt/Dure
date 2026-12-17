#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "app/Camera.h"
#include "app/SceneMesh.h"
#include "gfx/Renderer.h"
#include "verify/Deviation.h"
#include "zmap/ZMap.h"

namespace dure::viewer {

// 검증 결과(편차 색을 입힌 가공 후 형상)를 화면에 그리는 일을 맡는다.
//
// 검증은 격자 전체로 계산하지만(큰 금형은 격자점이 5,000만 개), 화면에는 픽셀 수만큼만 그리면 된다.
// 그래서 형상을 여러 "단계"로 그린다. 단계 k는 격자점을 2^k칸 간격으로 건너뛰어 잇는다.
//   단계 0      : 모든 격자점 (가장 정밀)
//   단계 k      : 2^k칸마다 정점 하나. 정점 수는 단계가 하나 오를 때마다 1/4이 된다
//   기본 단계   : 전체 정점이 kBaseVertexLimit 이하가 되는 가장 정밀한 단계. 항상 GPU에 올려 둔다
// 매 프레임 확대율을 보고 "정점 간격이 화면에서 약 1픽셀"이 되는 단계를 고른다 (select).
// 기본 단계보다 정밀한 단계가 필요하면, 형상을 타일로 나눠 **화면에 보이는 타일만** 그 단계로 만들어 올린다.
// 타일은 어느 단계든 정점이 가로세로 최대 kTileCells + 1개다 (단계가 높을수록 타일 하나가 넓은 영역을 덮는다).
//
// 건너뛴 격자점의 과삭이 화면에서 사라지면 안 된다. 그래서 단계 k의 정점은 자기 위치의 편차가 아니라
// 자기가 대표하는 2^k x 2^k칸 중 **가장 나쁜 격자점**의 색으로 칠한다 (DeviationLevel).
// 높이(Z)는 정점 위치의 값을 그대로 쓴다. 레이블과 수치는 이 클래스와 무관하게 전체 격자에서 나온다.
class ResultView {
public:
    static constexpr int kTileCells = 256;                    // 타일 한 변의 칸 수 (그 단계의 정점 간격 기준)
    static constexpr std::size_t kBaseVertexLimit = 2500000;  // 기본 단계의 전체 정점 수 한도
    static constexpr std::size_t kCacheVertexLimit = 6000000; // 올려 두는 정밀 타일의 정점 수 한도
    static constexpr int kLoadsPerFrame = 4;                  // 한 프레임에 새로 만드는 타일 수 (창이 끊기지 않게)

    // 편차를 2 x 2칸씩 묶어 줄인 것. 칸 하나가 원래 격자의 2^k x 2^k칸을 대표한다.
    // 대표값은 그 안에서 가장 나쁜 격자점의 편차와 분류다. 나쁜 순서: 과삭 > 미삭 > 공차 이내 > 설계 없음,
    // 분류가 같으면 편차의 크기가 큰 쪽.
    struct DeviationLevel {
        int nx = 0, ny = 0;
        std::vector<float> deviation;
        std::vector<verify::CellClass> cls;
    };

    // 작업 스레드에서 미리 만들어 두는 것 (GPU를 쓰지 않는다)
    struct Prepared {
        std::vector<DeviationLevel> levels; // levels[k - 1]이 단계 k (단계 0은 원래 편차를 그대로 쓴다)
        int baseLevel = 0;
        double maxExcess = 0.0, maxGouge = 0.0; // 색의 진하기 기준 (양수 크기)
        double minZ = 0.0, maxZ = 0.0;          // 형상의 높이 범위 (타일이 화면에 보이는지 판정할 때 쓴다)
        double bottomZ = 0.0;                   // 둘레의 옆면이 내려가는 높이
        std::vector<MeshData> baseTiles;        // 기본 단계의 모든 타일
    };
    static Prepared prepare(const zmap::ZMap& cut, const verify::DeviationMap& dev, double bottomZ);

    // cut과 dev는 이 객체가 있는 동안 그대로 있어야 한다 (정밀 타일을 만들 때 읽는다).
    // 기본 단계의 타일을 GPU에 올린다.
    ResultView(Renderer& renderer, const zmap::ZMap& cut, const verify::DeviationMap& dev,
               Prepared&& prepared);
    ~ResultView(); // 올려 둔 타일을 모두 내린다

    ResultView(const ResultView&) = delete;
    ResultView& operator=(const ResultView&) = delete;

    // 이번 프레임에 그릴 형상 번호를 out에 더한다.
    // 확대율에 맞는 단계의 타일이 아직 없으면 몇 개를 새로 만들어 올리고, 다 올라올 때까지는 거친 단계를 그린다.
    // 오래 쓰지 않은 정밀 타일은 한도를 넘으면 내린다.
    void select(const Camera& camera, int viewportWidth, int viewportHeight, std::vector<int>& out);

    // 방금 select가 고른 단계의 정점 간격 (mm). 범례에 보여 준다.
    double shownSpacing() const { return cut_.cell * (1 << shownLevel_); }

private:
    struct Tile {
        int meshId = -1;          // -1이면 GPU에 없다
        std::uint64_t lastUsed = 0; // 마지막으로 그린 프레임 번호
        std::size_t vertices = 0;
    };
    // 한 단계의 타일 배치
    struct Level {
        int nvx = 0, nvy = 0; // 이 단계의 정점 수 (가로, 세로)
        int ntx = 0, nty = 0; // 타일 수
        std::vector<Tile> tiles;
    };

    // 단계 level의 타일 (tx, ty)의 정점과 색인을 만든다. 격자 둘레에 닿는 타일에는 옆면도 붙인다.
    static MeshData buildTile(const zmap::ZMap& cut, const verify::DeviationMap& dev, const Prepared& p,
                              int level, int tx, int ty);
    static void levelSize(const zmap::ZMap& cut, int level, int& nvx, int& nvy, int& ntx, int& nty);

    // 단계 level에서 화면(여유 포함)에 걸치는 타일의 번호 (ty * ntx + tx)
    void visibleTiles(const Camera& camera, int w, int h, int level, std::vector<int>& out) const;
    void evict(); // 한도를 넘으면 이번 프레임에 쓰지 않은 정밀 타일을 오래된 것부터 내린다

    Renderer& renderer_;
    const zmap::ZMap& cut_;
    const verify::DeviationMap& dev_;
    Prepared data_;             // baseTiles는 올린 뒤 비운다
    std::vector<Level> levels_; // levels_[k]가 단계 k (0 ~ baseLevel)
    std::size_t cachedVertices_ = 0; // 올려 둔 정밀 타일(기본 단계 제외)의 정점 수
    std::uint64_t frame_ = 0;
    int shownLevel_ = 0;
    std::vector<int> scratch_;  // visibleTiles 결과를 담는 임시 목록
};

} // namespace dure::viewer
