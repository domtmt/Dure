#pragma once

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "app/Camera.h"
#include "app/Overlay.h"
#include "app/ResultView.h"
#include "app/SceneMesh.h"
#include "cad/DesignReader.h"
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

// 열려 있는 설계 형상.
// 화면에는 거칠게 나눈 삼각형을 그린다 (GPU 버퍼에만 있다). 검증에는 정밀하게 나눈 삼각형으로 만든
// 설계 높이(heights)를 쓴다. 설계 높이는 만드는 데 오래 걸리므로, 형상이 화면에 보인 뒤 사용자가
// 다른 일을 하는 동안 작업 스레드에서 미리 만들어 둔다 (JobKind::Prepare).
struct Design {
    cad::DesignModel model;        // 파일에서 읽은 형상. 필요한 오차로 삼각형을 만들 수 있다
    geom::Aabb bounds;             // 화면용 삼각형의 범위 (화면 맞춤, 축 길이)
    std::size_t displayTriangles = 0;
    std::shared_ptr<const cad::DesignHeights> heights; // 검증용 설계 높이. 아직 만들지 않았으면 비어 있다
};

// 열려 있는 NC 프로그램 하나. 여러 개를 함께 열 수 있고, 연 순서가 가공 순서다.
// 화면에는 툴패스(공구 끝점이 지나는 길)를 선으로 그리며, 프로그램마다 따로 숨길 수 있다.
// 선의 색은 프로그램과 무관하게 급속 이송은 주황, 가공 이송은 연두다 (NC 코드 패널의 색 띠와 같다).
struct Program {
    std::filesystem::path path;
    std::shared_ptr<const std::string> text; // 파일 내용 그대로. NC 코드 패널이 함께 가리킨다
    nc::NcParseResult parsed;
    geom::Aabb bounds;       // 모든 구간의 범위 (화면 맞춤용)
    bool visible = true;     // 툴패스를 화면에 그리는가. 검증에는 영향이 없다
    int meshId = -1;         // 툴패스 선 (GPU 버퍼)
    // 검증할 때는 모든 프로그램의 구간을 하나로 이어 붙인다. 그때 이 프로그램의 줄 번호에 더하는 값.
    // 결과에 적힌 줄 번호에서 어느 프로그램의 몇째 줄인지 되찾는 데 쓴다 (ViewerApp::lineName).
    std::uint32_t lineBase = 0;
};

// 사용자가 검증 결과 형상에서 고른 위치 하나. 그 위치의 편차와, 그 자리를 마지막으로 깎은 NC 줄을 보여 준다.
struct Selection {
    geom::Vec3 position;                                // 가공 후 형상 위의 점 (격자점)
    double deviation = 0.0;                             // 편차 (mm)
    verify::CellClass cls = verify::CellClass::NoData;  // 과삭, 미삭, 공차 이내, 미절삭
    std::uint32_t line = 0;                             // 검증 결과의 줄 번호 (Program::lineBase가 더해진 값). 0이면 미절삭
};

// 작업 스레드가 하는 일의 종류
enum class JobKind {
    OpenDesign, // 설계 형상 읽기 + 화면용 삼각형 만들기
    Prepare,    // 검증 준비: 설계 높이 만들기. 사용자가 기다리지 않는 작업이라 진행 판을 띄우지 않는다
    Verify,     // (준비가 안 되어 있으면) 설계 높이 만들기 + 검증 계산 + 결과 형상의 정점 만들기
    OpenPrograms, // NC 프로그램 읽기 + 해석 + 툴패스 선 만들기. 다른 작업과 따로 돈다 (ViewerApp::programJob_)
};

// 진행 판에 보여 줄 단계. 앞쪽 값은 cad::LoadStage와 같고, 그 뒤는 뷰어가 하는 단계다.
constexpr int kStagePrepareDisplay = 100; // 화면에 그릴 정점 만들기
constexpr int kStageVerify = 101;         // 검증 계산: 절삭, 편차, 영역 묶기. 진행률은 절삭이 대부분을 차지한다
constexpr int kStageNcRead = 110;         // NC 파일 읽기
constexpr int kStageNcParse = 111;        // NC 코드 해석
constexpr int kStageNcToolpath = 112;     // 툴패스 선 만들기

// 진행 판의 남은 시간 계산용: 지금 보여 주는 단계, 그 단계가 시작된 때와 그때의 진행률
struct ProgressClock {
    int stage = -1;
    std::chrono::steady_clock::time_point start;
    double startFraction = 0.0;
};

// 작업 스레드가 읽어 온 NC 프로그램 하나와 그 툴패스 선의 정점 (주 스레드가 GPU로 올린다)
struct LoadedProgram {
    Program program;
    MeshData lines;
};

// 다른 스레드에서 진행 중인 작업 한 건.
// 주 스레드(창, 그리기)와 작업 스레드가 함께 쓰므로 주고받는 값은 atomic으로 둔다.
struct Job {
    JobKind kind = JobKind::OpenDesign;
    std::wstring label;                            // 진행 판에 보여 줄 파일 이름
    std::chrono::steady_clock::time_point started; // 경과 시간 표시용
    std::thread worker;

    // 작업 스레드 → 주 스레드
    std::atomic<int> stage{ 0 };         // cad::LoadStage 값, 또는 kStage... 값
    std::atomic<double> fraction{ 0.0 }; // 진행률 (0~1)
    std::atomic<bool> known{ true };     // 지금 단계가 중간 진행률을 알려 주는가 (cad::LoadProgress::known)
    std::atomic<int> fileIndex{ 0 };     // OpenPrograms: 지금 읽는 파일이 paths의 몇째인가
    std::atomic<bool> done{ false };     // 작업 스레드가 끝났다
    // 주 스레드 → 작업 스레드
    std::atomic<bool> cancel{ false };   // 그만두라는 요청

    // 결과. 작업 스레드가 채우고, done이 true가 된 뒤에만 주 스레드가 읽는다.
    std::string error; // 비어 있지 않으면 실패
    bool canceled = false;

    // 화면에 그릴 정점. 만드는 데 시간이 걸리므로 작업 스레드에서 만들고, 주 스레드는 GPU로 올리기만 한다.
    MeshData display;               // OpenDesign: 설계 형상
    ResultView::Prepared resultView; // Verify: 편차 색을 입힌 가공 후 형상 (단계별 요약과 기본 단계의 타일)

    // OpenDesign의 입력과 결과
    std::filesystem::path path;
    Design design;

    // Prepare와 Verify의 입력과 결과
    cad::DesignModel model;                            // 설계 높이를 만들 형상
    VerifySettings settings;
    std::shared_ptr<const cad::DesignHeights> heights; // 이미 있으면 그대로 쓰고, 없으면 만들어 넣는다

    // Verify의 입력과 결과
    bool showDialog = false; // 끝나면 결과 대화 상자를 띄운다 (OpenPrograms: 경고와 오류를 메시지 상자로 알린다)
    nc::NcProgram program;   // 열린 프로그램을 모두 이어 붙인 것 (줄 번호 = Program::lineBase + 원래 줄 번호)
    double bottomZ = 0.0;    // 결과 형상의 옆면이 내려가는 높이 (설계 형상의 바닥)
    std::optional<VerifyResult> result;

    // OpenPrograms의 입력과 결과
    std::vector<std::filesystem::path> paths; // 열 파일들 (적힌 순서대로)
    std::vector<LoadedProgram> loaded;        // 읽는 데 성공한 프로그램
    std::string fileErrors;                   // 읽지 못한 파일들의 오류 (줄바꿈으로 구분)

    ProgressClock clock; // 진행 판의 남은 시간 계산용. 주 스레드만 쓴다
};

// 뷰어의 상태(열린 파일, 검증 결과, 카메라)와 메뉴 명령 처리, 화면 구성을 담당한다.
// 엔진(DureEngine)과 CAD 리더(DureCad)를 부르는 곳은 이 클래스뿐이다.
class ViewerApp {
public:
    ViewerApp(MainFrame& frame, Renderer& renderer);
    ~ViewerApp(); // 작업 중이면 그만두게 하고 작업 스레드가 끝나기를 기다린다

    // 메뉴 명령을 처리한다. 오류는 메시지 상자로 알린다.
    void handleCommand(int id);

    // 설계 형상을 다른 스레드에서 읽기 시작하고 바로 돌아온다. 창은 그동안 계속 움직인다.
    // 끝나면 update()가 결과를 화면에 반영하고, 실패했으면 메시지 상자로 알린다.
    // 읽기가 끝나면 이어서 검증 준비(설계 높이 만들기)를 백그라운드로 시작한다.
    // 백그라운드 준비 중에 부르면 그 준비를 그만두게 하고, 그것이 끝나는 대로 읽기 시작한다.
    void openDesign(const std::filesystem::path& path);

    // 검증을 다른 스레드에서 시작하고 바로 돌아온다. 설계 형상과 NC 프로그램이 없으면 예외를 던진다.
    // showDialog가 true이면 끝났을 때 결과 대화 상자를 띄운다.
    void startVerification(bool showDialog);
    // 설계 형상을 읽거나 검증을 준비하는 중이면 끝난 뒤에, 아니면 바로 검증을 시작한다.
    void runVerificationWhenReady(bool showDialog = false);

    // 사용자가 기다리는 작업(읽기, 검증)을 하는 중이거나 곧 시작할 예정인가.
    // 백그라운드 준비만 하고 있을 때는 false다.
    bool busy() const {
        return (job_ != nullptr && !quietJob()) || programJob_ != nullptr || pendingDesign_.has_value();
    }
    // 매 프레임 부른다. 작업이 끝났으면 결과를 받아 화면을 바꾼다.
    void update();

    // NC 프로그램들을 다른 스레드에서 읽기 시작하고 바로 돌아온다 (진행 판이 보인다).
    // 끝나면 update()가 목록 끝에 더한다. 이미 열린 파일이면 그 자리에서 내용만 바꾼다.
    // 읽지 못한 파일이 있어도 나머지는 연다. 이미 열려 있던 프로그램들은 그대로 남는다.
    // interactive가 true이면 해석 경고와 오류를 메시지 상자로, 아니면 콘솔로만 알린다.
    // 검증 중이거나 다른 NC 프로그램을 여는 중이면 예외를 던진다.
    void openPrograms(const std::vector<std::filesystem::path>& paths, bool interactive);
    void closeAllPrograms();

    // 마우스 조작을 카메라에 적용한다.
    void applyInput(const ViewInput& input, int viewportHeight);

    // 뷰 영역의 (x, y) 픽셀을 클릭했다: 검증 결과 형상에서 그 위치를 고르고, NC 코드 패널에 그 자리를 깎은 줄을 보여 준다.
    // 과삭, 미삭 레이블이 가리키는 위치 가까이를 누르면 그 위치를, 아니면 형상 위의 점을 고른다.
    // 형상 밖을 누르면 선택을 지운다. 검증 결과가 없거나 숨겨져 있으면 아무 일도 하지 않는다.
    void pick(int x, int y, int viewportWidth, int viewportHeight);

    // 현재 상태를 한 프레임 그린다. 그릴 수 없으면(최소화) false.
    bool drawFrame(int viewportWidth, int viewportHeight);
    void setGpuName(const std::string& name) { gpuName_ = name; }
    // 검증 결과를 설계 형상 위에 직접 표시할지 정한다 (명령줄의 --on-stock으로 끈다. 메뉴로도 바꿀 수 있다).
    // 검증 전에 불러 두면 결과가 나올 때 적용된다.
    void setShowOnDesign(bool on) { showOnDesign_ = on; }
    const std::optional<VerifyResult>& result() const { return result_; }

private:
    // 작업 스레드를 띄운다. slot은 그 작업을 들고 있을 자리(job_ 또는 programJob_)다.
    void startJob(std::unique_ptr<Job>& slot, std::unique_ptr<Job> job, void (*work)(Job&));
    void startPrepare();             // 검증 준비를 백그라운드로 시작한다 (이미 되어 있거나 작업 중이면 아무것도 안 한다)
    void finishOpenDesign(Job& job); // 끝난 읽기의 결과를 반영한다
    void finishPrepare(Job& job);    // 끝난 준비의 결과를 보관한다
    void finishVerify(Job& job);     // 끝난 검증의 결과를 반영한다
    void finishOpenPrograms(Job& job); // 읽어 온 NC 프로그램을 목록에 넣는다
    // 지금 도는 작업이 사용자가 기다리지 않는 백그라운드 준비인가.
    // 준비 중에 F5를 누르면 기다리는 작업으로 바뀌어 진행 판이 보인다.
    bool quietJob() const {
        return job_ != nullptr && job_->kind == JobKind::Prepare && !pendingVerify_.has_value();
    }
    void updateUi();          // 제목, 상태 표시줄, 메뉴 사용 가능 여부를 현재 상태에 맞춘다
    void showResultDialog();  // 검증 결과를 메시지 상자로 보여 준다
    // paths로 연 프로그램에 NC 해석 경고가 있으면 메시지 상자로 보여 준다 (메뉴로 열었을 때만 부른다)
    void showProgramWarnings(const std::vector<std::filesystem::path>& paths);
    void setStandardView(StandardView view); // 표준 뷰로 바꾸고 화면에 맞춘다
    void fitView();                          // 보이는 것 전체가 화면에 들어오게 한다
    void programsChanged();                  // 프로그램 목록이 바뀐 뒤: 줄 번호 기준, 결과, 화면을 정리한다
    nc::NcProgram combinedProgram() const;   // 검증용: 모든 프로그램의 구간을 연 순서대로 이어 붙인다
    // 검증 결과의 줄 번호가 어느 프로그램(index)의 몇째 줄(local, 1부터)인지 찾는다. 미절삭(0)이면 false.
    bool locateLine(std::uint32_t line, std::size_t& index, std::uint32_t& local) const;
    void select(const Selection& selection); // 위치를 고르고 NC 코드 패널을 그 줄로 옮긴다
    void clearSelection();
    // 검증 결과의 줄 번호를 "N120"으로, 프로그램이 여러 개면 "파일이름.nc N120"으로 바꾼다. 0이면 "미절삭".
    std::wstring lineName(std::uint32_t line) const;
    void showAbout();
    void clearResult();       // 검증 결과와 그 화면 형상을 버린다 (입력이 바뀌었을 때)
    // 설계 형상에 표시하는 중이고 검증 결과가 있는데 색 지도가 아직 없으면 만들어 GPU에 올린다.
    void updateColorMap();
    // 결과의 한 위치를 화면에 표시할 높이. 격자에 적힌 높이(cutZ)는 가공 후 형상의 것이므로,
    // 설계 형상에 표시하는 중에는 편차를 빼서 설계 형상의 표면에 붙인다 (레이블이 형상에서 떠 보이지 않게).
    double shownZ(double cutZ, double deviation) const { return drawingOnDesign() ? cutZ - deviation : cutZ; }
    // 지금 편차 색을 설계 형상 위에 그리고 있는가
    bool drawingOnDesign() const {
        return result_.has_value() && showResult_ && showOnDesign_ && designMeshId_ >= 0 && renderer_.hasColorMap();
    }
    void buildOverlay(int viewportWidth, int viewportHeight); // 배경, 범례, 레이블, 축 표시
    // 작업 중에 보이는 진행 판 하나를 top 높이에 그린다 (가로는 가운데)
    void buildProgressPanel(Job& job, int viewportWidth, double top);

    MainFrame& frame_;
    Renderer& renderer_;
    Camera camera_;
    TextAtlas atlas_;  // 글자 텍스처 (overlay_보다 먼저 만들어져야 한다)
    Overlay overlay_;
    int designMeshId_ = -1; // 설계 형상
    // 보기 툴바의 켜짐/꺼짐. 검증 결과가 보이는 동안에는 설계 형상을 그리지 않는다
    // (둘을 겹쳐 그리면 과삭 부위가 설계 형상에 가려진다). 결과를 숨기면 설계 형상이 다시 보인다.
    bool showDesign_ = true;
    bool showResult_ = true;
    // 검증 결과를 어디에 그리는가.
    // true (기본): 설계 형상 위에 편차 색을 직접 입힌다. 형상의 각 점은 위에서 내려다본 자기 XY 위치의 편차 색을 받는다.
    // false: 가공 후 형상(소재를 깎은 모양)에 편차 색을 입힌다.
    bool showOnDesign_ = true;
    bool showCode_ = true;  // 오른쪽의 NC 코드 패널
    bool showLabels_ = true; // 과삭, 미삭 위치의 NC 줄 레이블 (고른 위치의 레이블은 끄더라도 보인다)
    VerifySettings settings_;
    std::string gpuName_;

    std::filesystem::path designPath_;
    std::optional<Design> design_;
    std::vector<Program> programs_; // 열린 NC 프로그램 (연 순서 = 가공 순서)
    std::optional<VerifyResult> result_;
    // 편차 색을 입힌 가공 후 형상. result_의 격자를 읽으므로 result_보다 먼저 없앤다 (clearResult)
    std::unique_ptr<ResultView> resultView_;
    std::optional<Selection> selection_; // 결과 형상에서 고른 위치 (result_가 있을 때만)
    // 고른 위치를 깎은 NC 줄: 어느 프로그램(programs_의 번호)의 몇째 줄인지와, 그 줄이 만든 구간들.
    // 툴패스 목록에서 그 프로그램을, 화면에서 그 구간을 강조하는 데 쓴다. 미절삭 자리를 골랐으면 selectedLine_이 0이다.
    std::size_t selectedProgram_ = 0;
    std::uint32_t selectedLine_ = 0;
    std::vector<nc::Segment> selectedPath_;

    std::unique_ptr<Job> job_;       // 작업 중일 때만 있다 (한 번에 하나): 설계 형상 읽기, 검증 준비, 검증
    // NC 프로그램을 읽는 작업. job_과 따로 돌 수 있다 (설계 형상을 읽거나 검증을 준비하는 동안 NC를 연다).
    // 검증과는 함께 돌지 않는다: 검증 중에는 NC를 열 수 없고, NC를 여는 중에 요청한 검증은 다 연 뒤에 시작한다.
    std::unique_ptr<Job> programJob_;
    // 지금 하는 작업(설계 형상 읽기, 준비, NC 프로그램 읽기)이 모두 끝나면 검증을 시작한다. 값은 결과 대화 상자를 띄울지 여부
    std::optional<bool> pendingVerify_;
    // 백그라운드 준비를 그만두게 해 놓고, 그것이 끝나면 열 설계 형상
    std::optional<std::filesystem::path> pendingDesign_;
};

} // namespace dure::viewer
