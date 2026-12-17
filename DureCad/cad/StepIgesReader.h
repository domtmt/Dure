#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include "cad/LoadProgress.h"
#include "geom/Mesh.h"

namespace dure::cad {

// 곡면을 삼각형으로 나눌 때의 허용 오차.
// 검증에 쓰는 삼각형은 이 오차가 편차에 그대로 더해지므로 검증 공차보다 충분히 작아야 한다.
// 화면에 그리는 삼각형은 훨씬 거칠어도 된다. 오차가 작을수록 삼각형 수와 시간, 메모리가 크게 늘어난다.
struct TessellationOptions {
    // 곡면과 삼각형 사이의 최대 거리 (mm). 작을수록 정확하고 삼각형이 많아진다.
    double chordTolerance = 0.001;
    // 이웃한 삼각형 변 사이의 최대 꺾임각 (라디안). 반경이 작은 곡면을 거칠게 나누지 않도록 한다.
    double angleTolerance = 0.35; // 약 20도
};

// STEP, IGES 파일에서 읽은 곡면 형상. 한 번 읽어 두고 서로 다른 오차로 여러 번 삼각형을 만들 수 있다.
// 내용(OpenCASCADE 형상)은 StepIgesReader.cpp 안에만 있고, 복사하면 같은 형상을 함께 가리킨다.
class SurfaceShape {
public:
    struct Impl;
    bool empty() const { return impl == nullptr; }
    std::shared_ptr<Impl> impl;
};

// STEP 파일(.stp, .step)을 읽어 곡면 형상으로 바꾼다. 길이 단위는 mm로 변환된다.
// 삼각형은 만들지 않는다. 파일을 읽을 수 없으면 std::runtime_error를 던진다.
// progress를 주면 진행 상황(이 함수 안에서 0~1)을 알려 주고, 그 함수가 false를 돌려주면 LoadCanceled를 던진다.
SurfaceShape loadStep(const std::filesystem::path& path, const ProgressCallback& progress = {});

// IGES 파일(.igs, .iges)을 읽어 곡면 형상으로 바꾼다. 면 사이의 틈을 줄이기 위해 면을 봉합(sewing)한다.
// 그 밖은 loadStep과 같다.
SurfaceShape loadIges(const std::filesystem::path& path, const ProgressCallback& progress = {});

// 곡면 형상을 파일로 저장한다 (OCCT 이진 형식, 삼각형은 넣지 않는다). 다음에 같은 설계를 열 때
// STEP, IGES를 다시 변환하지 않고 이 파일을 읽으면 훨씬 빠르다 (변환 10~25초 → 읽기 1초 미만).
// tag는 어떤 설계 파일의 결과인지 나타내는 문자열로, 파일 첫머리에 적어 둔다.
// 저장하지 못하면 false를 돌려준다 (예외를 던지지 않는다).
bool saveShape(const SurfaceShape& shape, const std::filesystem::path& file, const std::string& tag);

// saveShape로 저장한 파일을 읽는다. 파일이 없거나, tag가 다르거나, 다른 OCCT 버전으로 저장했거나,
// 내용이 깨졌으면 빈 SurfaceShape를 돌려준다 (예외를 던지지 않는다). source는 오류 메시지에 쓸 원본 경로.
// progress를 주면 읽은 양에 따라 진행 상황(0~1)을 알리고, 그 함수가 false를 돌려주면 LoadCanceled를 던진다.
SurfaceShape loadSavedShape(const std::filesystem::path& file, const std::string& tag,
                            const std::filesystem::path& source, const ProgressCallback& progress = {});

// 삼각형을 만드는 라이브러리와 버전 (예: "OCCT 7.9.1"). 버전이 다르면 같은 오차로 나눠도 삼각형이
// 달라질 수 있으므로, 삼각형에서 나온 결과를 저장할 때 함께 적어 둔다.
std::string tessellatorVersion();

// 곡면 형상을 삼각형으로 나눈다. 같은 형상에 여러 번 부를 수 있지만 동시에 부르면 안 된다.
// 면이 없으면 std::runtime_error를 던진다. progress는 이 함수 안에서 0~1이다.
geom::Mesh tessellate(const SurfaceShape& shape, const TessellationOptions& options = {},
                      const ProgressCallback& progress = {});

// 읽기와 삼각형 만들기를 한 번에 한다 (loadStep + tessellate). progress는 전체에서 0~1이다.
geom::Mesh readStep(const std::filesystem::path& path, const TessellationOptions& options = {},
                    const ProgressCallback& progress = {});

// 읽기와 삼각형 만들기를 한 번에 한다 (loadIges + tessellate).
geom::Mesh readIges(const std::filesystem::path& path, const TessellationOptions& options = {},
                    const ProgressCallback& progress = {});

} // namespace dure::cad
