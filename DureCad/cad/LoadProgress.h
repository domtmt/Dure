#pragma once

#include <functional>
#include <stdexcept>

namespace dure::cad {

// 설계 형상을 읽는 단계. 위에서 아래 순서로 진행한다.
enum class LoadStage {
    ReadFile,   // 파일을 읽어 해석한다 (STEP, IGES 원본은 중간 진행률을 알 수 없다: LoadProgress::known)
    Convert,    // 파일 내용을 곡면 형상으로 바꾼다
    Sew,        // 면 사이의 틈을 봉합한다 (IGES만)
    Tessellate, // 곡면을 삼각형으로 나눈다
    Collect,    // 삼각형을 Mesh로 모은다
    Heights,    // 삼각형을 격자에 투영해 설계 높이를 만든다 (DesignModel::heights만)
};

// 진행 상황
struct LoadProgress {
    LoadStage stage = LoadStage::ReadFile;
    double fraction = 0.0; // 전체 작업 중 끝난 비율 (0~1). 줄어들지 않는다
    // 지금 단계가 중간 진행률을 알려 주는가. false이면 그 단계가 끝날 때까지 fraction이 멈춰 있다
    // (STEP, IGES 파일을 해석하는 동안: OCCT가 이 일의 진행률을 알려 주지 않는다).
    bool known = true;
};

// 진행 상황을 받는 함수. 리더를 부른 스레드, 또는 리더가 쓰는 작업 스레드에서 불린다
// (동시에 두 번 불리지는 않는다). 오래 걸리는 일을 하면 읽기가 그만큼 느려진다.
// false를 돌려주면 읽기를 그만두고 LoadCanceled를 던진다.
using ProgressCallback = std::function<bool(const LoadProgress&)>;

// 진행 상황 함수가 false를 돌려주어 읽기를 그만두었음을 알리는 예외
struct LoadCanceled : std::runtime_error {
    LoadCanceled() : std::runtime_error("design: loading was canceled") {}
};

} // namespace dure::cad
