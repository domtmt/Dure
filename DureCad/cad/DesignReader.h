#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

#include "cad/LoadProgress.h"
#include "cad/StepIgesReader.h"
#include "geom/Aabb.h"
#include "geom/Mesh.h"
#include "zmap/ZMap.h"

namespace dure::cad {

// 검증에 쓰는 설계 높이: XY 격자점마다 설계 형상에서 가장 높은 Z.
// 검증은 설계 형상을 이 높이로만 쓴다 (가공 후 높이에서 이것을 빼면 편차다). 삼각형은 이것을 만들 때만 필요하다.
struct DesignHeights {
    zmap::ZMap map;            // 격자점마다 가장 높은 Z. 형상이 덮지 않는 칸은 ZMap::kNoZ. line은 비어 있다
    geom::Aabb bounds;         // 높이를 만든 삼각형의 범위. zmap::makeStock에 넘기면 map과 같은 격자의 소재가 나온다
    std::size_t triangles = 0; // 높이를 만든 삼각형 수
    bool fromCache = false;    // 계산을 건너뛰고 저장해 둔 결과를 읽었으면 true
};

// 파일에서 읽은 설계 형상. 한 번 읽어 두고 필요한 오차로 삼각형을 여러 번 만들 수 있다.
// 화면에는 거친 삼각형을, 검증에는 정밀한 삼각형을 쓰기 위한 것이다.
//   STEP, IGES: 곡면 형상을 보관하고, tessellate를 부를 때마다 그 오차로 삼각형을 만든다
//   STL       : 파일의 삼각형을 보관하고, tessellate는 오차와 관계없이 그것을 돌려준다
// 복사하면 같은 형상을 함께 가리킨다 (복사 비용이 없다).
class DesignModel {
public:
    // 확장자에 맞는 리더로 파일을 읽는다. 대소문자는 구분하지 않는다.
    //   .stl → io::readStl,  .stp/.step → loadStep,  .igs/.iges → loadIges
    // 지원하지 않는 확장자이거나 읽을 수 없으면 std::runtime_error를 던진다.
    // progress(이 함수 안에서 0~1)가 false를 돌려주면 LoadCanceled를 던진다.
    //
    // cacheDir을 주면 STEP, IGES의 변환 결과를 그 폴더에 저장해 두고, 같은 파일(경로, 크기, 수정 시각이
    // 같은 파일)을 다시 열 때 변환을 건너뛴다. 폴더가 없으면 만든다. 비워 두면 저장하지도 읽지도 않는다.
    static DesignModel load(const std::filesystem::path& path, const ProgressCallback& progress = {},
                            const std::filesystem::path& cacheDir = {});

    // 삼각형을 만든다. 같은 형상에 여러 번 부를 수 있지만 동시에 부르면 안 된다.
    // progress(이 함수 안에서 0~1)가 false를 돌려주면 LoadCanceled를 던진다.
    geom::Mesh tessellate(const TessellationOptions& options = {},
                          const ProgressCallback& progress = {}) const;

    // 검증에 쓰는 설계 높이를 만든다: options의 오차로 삼각형을 만들고(STL은 파일의 삼각형),
    // 간격이 cell(mm)인 격자에 투영한다. 격자는 zmap::makeStock(삼각형의 범위, cell, ...)과 같다.
    // 삼각형은 돌려주지 않고 버린다. 같은 형상에 tessellate와 동시에 부르면 안 된다.
    //
    // load에 cacheDir을 준 STEP, IGES는 결과를 그 폴더에 저장해 두고, 같은 파일을 같은 cell과 options로
    // 다시 부르면 저장한 것을 읽는다 (삼각형을 만들지 않으므로 수십 초가 1초 안쪽으로 줄어든다).
    // progress(이 함수 안에서 0~1)가 false를 돌려주면 LoadCanceled를 던진다.
    DesignHeights heights(double cell, const TessellationOptions& options = {},
                          const ProgressCallback& progress = {}) const;

    // 곡면 형상(STEP, IGES)이면 true. false(STL)이면 오차를 바꿔도 삼각형이 같다.
    bool hasSurfaces() const { return !surfaces_.empty(); }

    // 변환을 건너뛰고 저장해 둔 결과를 읽었으면 true
    bool fromCache() const { return fromCache_; }

private:
    SurfaceShape surfaces_;                     // STEP, IGES일 때
    std::shared_ptr<const geom::Mesh> mesh_;    // STL일 때
    bool fromCache_ = false;
    // 저장 폴더와 설계 파일을 구별하는 문자열. load에 cacheDir을 준 STEP, IGES만 채워진다
    std::filesystem::path cacheDir_;
    std::string cacheTag_;
};

// 변환 결과를 저장해 두는 기본 폴더: %LOCALAPPDATA%\Dure\cache. 알 수 없으면 빈 경로.
std::filesystem::path defaultCacheDir();

// 저장 폴더 전체 크기의 한도. 넘으면 오래 쓰지 않은 파일부터 지운다.
// 설계 높이는 격자점마다 8바이트라 큰 금형은 수백 MB가 된다 (800 x 600 mm, 간격 0.1 mm에서 약 400 MB).
constexpr std::uintmax_t kCacheLimitBytes = 4ull * 1024 * 1024 * 1024; // 4 GB

// 읽기와 삼각형 만들기를 한 번에 한다 (DesignModel::load + tessellate). progress는 전체에서 0~1이다.
// 한 가지 오차로 한 번만 쓸 때 편하다 (CutDiffCli).
geom::Mesh readDesign(const std::filesystem::path& path, const TessellationOptions& options = {},
                      const ProgressCallback& progress = {});

} // namespace dure::cad
