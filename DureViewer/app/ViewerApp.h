#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "app/Camera.h"
#include "app/Overlay.h"
#include "geom/Mesh.h"
#include "gfx/Renderer.h"
#include "nc/NcParser.h"
#include "nc/Tool.h"
#include "platform/MainFrame.h"
#include "platform/TextAtlas.h"
#include "verify/Deviation.h"
#include "zmap/ZMap.h"

namespace dure::viewer {

// 검증 조건. 지금은 고정값이고, 이후 설정 대화 상자에서 바꿀 수 있게 한다.
struct VerifySettings {
    double toolDiameter = 6.0; // 볼 엔드밀 지름 (mm)
    double cell = 0.1;         // 격자 간격 (mm)
    double tolerance = 0.01;   // 공차 (mm)
    double stock = 1.0;        // 소재 여유량 (mm)
};

// 검증 결과 요약
struct VerifyResult {
    zmap::ZMap cut;                     // 가공 후 소재 (덱셀)
    verify::DeviationMap deviation;
    std::vector<verify::Region> gouges; // 과삭 영역 (편차가 큰 순서)
    std::vector<verify::Region> excess; // 미삭 영역 (편차가 큰 순서)
};

// 뷰어의 상태(열린 파일, 검증 결과, 카메라)와 메뉴 명령 처리, 화면 구성을 담당한다.
// 엔진(DureEngine)을 부르는 곳은 이 클래스뿐이다.
class ViewerApp {
public:
    ViewerApp(MainFrame& frame, Renderer& renderer);

    // 메뉴 명령을 처리한다. 오류는 메시지 상자로 알린다.
    void handleCommand(int id);

    // 아래 함수들은 실패하면 예외를 던진다.
    void openDesign(const std::filesystem::path& path);
    void openProgram(const std::filesystem::path& path);
    void runVerification();

    // 마우스 조작을 카메라에 적용한다.
    void applyInput(const ViewInput& input, int viewportHeight);

    // 현재 상태를 한 프레임 그린다. 그릴 수 없으면(최소화) false.
    bool drawFrame(int viewportWidth, int viewportHeight);
    void setGpuName(const std::string& name) { gpuName_ = name; }
    const std::optional<VerifyResult>& result() const { return result_; }

private:
    void updateUi();          // 제목, 상태 표시줄, 메뉴 사용 가능 여부를 현재 상태에 맞춘다
    void showResultDialog();  // 검증 결과를 메시지 상자로 보여 준다
    void showAbout();
    void rebuildScene();      // 열린 파일과 검증 결과에 맞춰 화면에 그릴 형상을 다시 만든다
    void buildOverlay(int viewportWidth, int viewportHeight); // 배경, 범례, 레이블, 축 표시

    MainFrame& frame_;
    Renderer& renderer_;
    Camera camera_;
    TextAtlas atlas_;  // 글자 텍스처 (overlay_보다 먼저 만들어져야 한다)
    Overlay overlay_;
    int designMeshId_ = -1; // 설계 형상 (검증 전에만 보인다)
    int resultMeshId_ = -1; // 편차 색을 입힌 가공 후 형상
    int axesMeshId_ = -1;   // 공작물 좌표계 축
    VerifySettings settings_;
    std::string gpuName_;

    std::filesystem::path designPath_;
    std::filesystem::path programPath_;
    std::optional<geom::Mesh> mesh_;
    std::optional<nc::NcParseResult> program_;
    std::optional<VerifyResult> result_;
};

} // namespace dure::viewer
