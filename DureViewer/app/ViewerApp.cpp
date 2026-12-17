#include "app/ViewerApp.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <exception>
#include <fstream>
#include <sstream>
#include <stdexcept>

#include "app/SceneMesh.h"
#include "cad/DesignReader.h"
#include "platform/FileDialog.h"
#include "util/Progress.h"
#include "zmap/BallCut.h"
#include "zmap/ZMap.h"

namespace dure::viewer {

namespace {

// printf 형식으로 유니코드 문자열을 만든다.
template <typename... Args>
std::wstring format(const wchar_t* fmt, Args... args) {
    wchar_t buffer[512];
    std::swprintf(buffer, std::size(buffer), fmt, args...);
    return buffer;
}

// 예외 메시지(영문 ASCII)를 유니코드로 바꾼다.
std::wstring widen(const char* text) {
    std::wstring out;
    for (const char* p = text; *p; ++p) out.push_back(static_cast<unsigned char>(*p));
    return out;
}

// Windows 색(COLORREF)을 0~1 색으로 바꾼다.
Color fromRgb(COLORREF rgb) {
    return Color{ GetRValue(rgb) / 255.0f, GetGValue(rgb) / 255.0f, GetBValue(rgb) / 255.0f, 1.0f };
}

// 툴패스 색. 모든 프로그램이 같은 색을 쓴다: 급속 이송은 주황, 가공 이송은 연두.
// NC 코드 패널이 줄 번호 옆에 칠하는 색 띠와 같은 색이라 값은 CodePanel.h에 있다.
const Color kRapidColor = fromRgb(kRapidRgb);
const Color kFeedColor = fromRgb(kFeedRgb);

// 선(툴패스, 축)을 면보다 보는 사람 쪽으로 당기는 양 (화면 픽셀 수에 해당하는 길이).
// 공구 끝점은 가공된 면 위를 지나므로, 당기지 않으면 선이 면에 묻혀 끊겨 보인다.
constexpr double kLineLiftPixels = 1.5;

// 레이블이 가리키는 위치에서 이만큼(픽셀) 안쪽을 누르면 그 위치를 고른 것으로 본다.
constexpr double kPickRadiusPixels = 14.0;

// 과삭 영역 레이블을 붙이는 최대 개수 (편차가 큰 순서)
constexpr std::size_t kMaxGougeLabels = 20;

// 고른 위치를 깎은 NC 줄의 구간을 화면에서 강조할 때의 최대 개수 (원호를 잘게 나눈 줄 대비)
constexpr std::size_t kMaxSelectedSegments = 4096;

} // namespace

ViewerApp::ViewerApp(MainFrame& frame, Renderer& renderer)
    : frame_(frame), renderer_(renderer), atlas_(Renderer::kTextAtlasSize), overlay_(atlas_) {
    updateUi();
}

ViewerApp::~ViewerApp() {
    for (std::unique_ptr<Job>* slot : { &job_, &programJob_ }) {
        if (!*slot) continue;
        (*slot)->cancel = true;
        (*slot)->worker.join();
    }
}

// ---------------------------------------------------------------------------
// 작업 스레드에서 도는 함수들. Job에 담긴 값만 쓰고 ViewerApp의 멤버는 건드리지 않는다.
// ---------------------------------------------------------------------------

namespace {

// 화면에 그릴 삼각형을 만들 때의 오차. 눈으로 보기에 충분한 값이다.
// 검증에는 쓰지 않는다 (설계 높이는 cad::TessellationOptions의 기본값 0.001 mm로 따로 나눠 만든다).
constexpr cad::TessellationOptions kDisplayTessellation{ 0.05, 0.35 };

// 리더가 알려 주는 진행률(0~1)을 전체 진행률의 [lo, hi] 구간으로 옮겨 Job에 적는 함수를 만든다.
// 그만두라는 요청이 있었으면 false를 돌려주어 리더가 LoadCanceled를 던지게 한다.
cad::ProgressCallback relayProgress(Job& job, double lo, double hi) {
    return [&job, lo, hi](const cad::LoadProgress& p) {
        job.stage = static_cast<int>(p.stage);
        job.known = p.known;
        job.fraction = lo + (hi - lo) * p.fraction;
        return !job.cancel.load();
    };
}

// 설계 형상 열기: 파일 읽기 → 화면용 삼각형 → 화면에 그릴 정점
// 진행률의 몫은 읽기 60%, 삼각형 25%, 정점 15%다 (어림값. 실제 비율은 파일 형식과 크기에 따라 다르다).
void openDesignWork(Job& job) {
    constexpr double kLoadDone = 0.60, kTessellateDone = 0.85;
    // 변환 결과를 저장해 두는 폴더를 넘긴다. 같은 파일을 다시 열면 변환을 건너뛴다.
    job.design.model =
        cad::DesignModel::load(job.path, relayProgress(job, 0.0, kLoadDone), cad::defaultCacheDir());
    const geom::Mesh mesh =
        job.design.model.tessellate(kDisplayTessellation, relayProgress(job, kLoadDone, kTessellateDone));
    job.design.bounds = mesh.bounds();
    job.design.displayTriangles = mesh.triangles.size();

    job.known = true;
    job.fraction = kTessellateDone;
    job.stage = kStagePrepareDisplay;
    job.display = buildDesignMesh(mesh, [&job, kTessellateDone](double fraction) {
        job.fraction = kTessellateDone + (1.0 - kTessellateDone) * fraction;
        return !job.cancel.load();
    });
}

// NC 파일 내용을 통째로 읽는다. 조각마다 progress로 진행 상황(0~1)을 알린다.
// 줄 끝의 CR LF는 LF로 바꾸고, Ctrl+Z(0x1A, 옛 전송 프로그램이 붙이는 파일 끝 표시)부터는 버린다.
std::string readProgramText(const std::filesystem::path& path, const util::Progress& progress) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("NC: cannot open file: " + path.string());
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) throw std::runtime_error("NC: cannot open file: " + path.string());

    constexpr std::size_t kChunk = std::size_t{ 1 } << 20;
    std::string text(static_cast<std::size_t>(size), '\0');
    std::size_t done = 0;
    while (done < text.size()) {
        const std::size_t want = (std::min)(kChunk, text.size() - done);
        file.read(text.data() + done, static_cast<std::streamsize>(want));
        const std::size_t got = static_cast<std::size_t>(file.gcount());
        if (got == 0) break;
        done += got;
        util::report(progress, static_cast<double>(done) / static_cast<double>(text.size()));
    }
    text.resize(done);

    std::size_t out = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\x1A') break;
        if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue;
        text[out++] = c;
    }
    text.resize(out);
    return text;
}

// NC 프로그램 열기: 파일마다 읽기 → 해석 → 범위와 툴패스 선의 정점.
// 한 파일이 실패해도 나머지는 계속 연다. 실패한 것은 job.fileErrors에 모은다.
// 진행률은 파일 크기에 비례해 나누고, 한 파일 안에서는 읽기 10%, 해석 75%, 선 15%다 (잰 시간으로 정한 어림값).
void openProgramsWork(Job& job) {
    constexpr double kReadDone = 0.10, kParseDone = 0.85;

    std::vector<double> sizes;
    double total = 0.0;
    for (const std::filesystem::path& path : job.paths) {
        std::error_code ec;
        const std::uintmax_t size = std::filesystem::file_size(path, ec);
        sizes.push_back(ec ? 1.0 : static_cast<double>(size) + 1.0); // 빈 파일도 몫이 0이 되지 않게 1을 더한다
        total += sizes.back();
    }

    double before = 0.0; // 앞 파일들의 크기 합
    for (std::size_t i = 0; i < job.paths.size(); ++i) {
        const std::filesystem::path& path = job.paths[i];
        const double begin = before / total, share = sizes[i] / total;
        before += sizes[i];
        // 이 파일 안에서의 진행률(0~1)을 전체 진행률로 옮겨 적는다. 그만두라는 요청이 있었으면 false.
        const auto within = [&job, begin, share](double lo, double hi) {
            return [&job, begin, share, lo, hi](double fraction) {
                job.fraction = begin + share * (lo + (hi - lo) * fraction);
                return !job.cancel.load();
            };
        };
        job.fileIndex = static_cast<int>(i);
        job.stage = kStageNcRead;
        try {
            // 파일 내용은 해석에도 쓰고, NC 코드 패널이 줄을 보여 주는 데도 쓴다.
            // (둘이 같은 내용을 보므로 구간의 줄 번호와 패널의 줄 번호가 어긋나지 않는다.)
            LoadedProgram item;
            Program& program = item.program;
            program.path = path;
            program.text = std::make_shared<const std::string>(readProgramText(path, within(0.0, kReadDone)));

            job.stage = kStageNcParse;
            program.parsed = nc::parseNcText(*program.text, within(kReadDone, kParseDone));

            job.stage = kStageNcToolpath;
            const util::Progress lines = within(kParseDone, 1.0);
            util::report(lines, 0.0);
            for (const nc::Segment& seg : program.parsed.program.segments) {
                program.bounds.expand(seg.start);
                program.bounds.expand(seg.end);
            }
            util::report(lines, 0.3);
            if (!program.parsed.program.segments.empty()) {
                // 색은 이동 종류로만 정해진다.
                const float cut[4] = { kFeedColor.r, kFeedColor.g, kFeedColor.b, 1.0f };
                const float rapid[4] = { kRapidColor.r, kRapidColor.g, kRapidColor.b, 1.0f };
                item.lines = buildToolpath(program.parsed.program, cut, rapid);
            }
            util::report(lines, 1.0);

            std::printf("program: %s (%zu segments, %zu warnings)\n", path.string().c_str(),
                        program.parsed.program.segments.size(), program.parsed.warnings.size());
            for (const std::string& w : program.parsed.warnings) std::printf("  %s\n", w.c_str());
            job.loaded.push_back(std::move(item));
        } catch (const util::Canceled&) {
            throw;
        } catch (const std::exception& e) {
            job.fileErrors += std::string(job.fileErrors.empty() ? "" : "\n") + e.what();
        }
    }
    job.fraction = 1.0;
}

// 검증 준비: 설계 높이가 없거나 격자 간격이 달라졌으면 만든다.
// 곡면을 정밀하게 나누느라 오래 걸리지만, 같은 파일로 한 번 만든 적이 있으면 저장해 둔 것을 읽는다.
void prepareWork(Job& job) {
    if (job.heights && job.heights->map.cell == job.settings.cell) return;
    job.heights.reset(); // 간격이 다른 옛 높이는 먼저 놓아 메모리를 줄인다
    job.heights = std::make_shared<const cad::DesignHeights>(
        job.model.heights(job.settings.cell, cad::TessellationOptions{}, relayProgress(job, 0.0, 1.0)));
}

// 검증: (준비가 안 되어 있으면) 설계 높이 → 소재 → 절삭 → 설계와 비교 → 영역 묶기 → 화면에 그릴 정점
// 계산 순서는 CutDiffCli와 같다.
void verifyWork(Job& job) {
    prepareWork(job);
    const cad::DesignHeights& design = *job.heights;

    // 검증 계산의 진행률: 시간의 대부분인 절삭이 0~92%, 편차 계산과 영역 묶기가 그 뒤, 화면 준비가 마지막 2%다.
    // (비율은 큰 프로그램에서 잰 시간으로 정한 어림값이다.)
    constexpr double kCutShare = 0.92, kDeviationDone = 0.94, kRegionsDone = 0.98;
    job.fraction = 0.0;
    job.stage = kStageVerify;
    const auto checkCancel = [&job] {
        if (job.cancel.load()) throw cad::LoadCanceled();
    };

    nc::Tool tool;
    tool.type = nc::ToolType::Ball;
    tool.diameter = job.settings.toolDiameter;
    tool.cornerRadius = tool.radius();

    // 단계별로 걸린 시간을 재서 콘솔에 적는다 (어디가 느린지 볼 수 있게).
    auto mark = std::chrono::steady_clock::now();
    const auto lap = [&mark] {
        const auto now = std::chrono::steady_clock::now();
        const double seconds = std::chrono::duration<double>(now - mark).count();
        mark = now;
        return seconds;
    };

    checkCancel();
    // 설계 높이를 만든 삼각형의 범위로 소재를 만들면 설계 높이와 같은 격자가 된다.
    zmap::ZMap cut = zmap::makeStock(design.bounds, job.settings.cell, job.settings.stock);
    checkCancel();
    const double stockSeconds = lap();
    // 절삭하는 스레드들이 진행률을 알려 온다. 취소하면 false를 돌려주어 중간에 그만두게 한다.
    zmap::simulate(cut, job.program, tool, [&job, kCutShare](double fraction) {
        job.fraction = kCutShare * fraction;
        return !job.cancel.load();
    });
    checkCancel();
    job.fraction = kCutShare;
    const double cutSeconds = lap();

    VerifyResult r;
    r.deviation = verify::computeDeviation(cut, design.map, job.settings.tolerance);
    job.fraction = kDeviationDone;
    const double deviationSeconds = lap();
    r.gouges = verify::findRegions(r.deviation, cut, verify::CellClass::Gouge);
    r.excess = verify::findRegions(r.deviation, cut, verify::CellClass::Excess);
    checkCancel();
    job.fraction = kRegionsDone;
    const double regionSeconds = lap();

    // 화면에 그릴 준비: 단계별 편차 요약과, 형상 전체를 거칠게 덮는 기본 단계의 정점 (ResultView 참고)
    job.stage = kStagePrepareDisplay;
    job.resultView = ResultView::prepare(cut, r.deviation, job.bottomZ);
    std::printf("verification steps: stock %.2f s, cut %.2f s, deviation %.2f s, regions %.2f s, display %.2f s\n",
                stockSeconds, cutSeconds, deviationSeconds, regionSeconds, lap());
    r.cut = std::move(cut);
    job.result = std::move(r);
}

} // namespace

void ViewerApp::startJob(std::unique_ptr<Job>& slot, std::unique_ptr<Job> job, void (*work)(Job&)) {
    slot = std::move(job);
    slot->started = std::chrono::steady_clock::now();

    Job* j = slot.get(); // 작업 스레드가 끝나 join할 때까지 slot은 비워지지 않는다
    j->worker = std::thread([j, work] {
        try {
            work(*j);
        } catch (const cad::LoadCanceled&) {
            j->canceled = true;
        } catch (const util::Canceled&) {
            j->canceled = true;
        } catch (const std::exception& e) {
            j->error = e.what();
        } catch (...) {
            j->error = "unknown error in background job";
        }
        j->done = true; // 반드시 마지막에. 이 뒤로는 주 스레드가 결과를 읽는다
    });
    updateUi();
}

void ViewerApp::handleCommand(int id) {
    try {
        switch (id) {
        case kCmdOpenDesign:
            if (job_ && !quietJob()) break; // 읽기나 검증 중에는 새로 열지 않는다 (백그라운드 준비 중에는 된다)
            if (const auto path = showOpenFileDialog(
                    frame_.hwnd(), L"설계 형상 열기",
                    L"설계 형상 (*.stl;*.stp;*.step;*.igs;*.iges)\0*.stl;*.stp;*.step;*.igs;*.iges\0"
                    L"STL 파일 (*.stl)\0*.stl\0STEP 파일 (*.stp;*.step)\0*.stp;*.step\0"
                    L"IGES 파일 (*.igs;*.iges)\0*.igs;*.iges\0모든 파일 (*.*)\0*.*\0")) {
                openDesign(*path);
            }
            break;
        case kCmdOpenProgram:
            if (programJob_) break; // 이미 여는 중이다
            if (job_ && !quietJob() && job_->kind != JobKind::OpenDesign) break; // 검증 중에는 입력을 바꾸지 않는다
            // 여러 파일을 한 번에 고를 수 있다. 고른 파일은 이미 열린 프로그램 뒤에 더해진다.
            // 다른 스레드에서 읽고, 끝나면 update()가 목록에 넣은 뒤 경고와 오류를 알린다.
            openPrograms(showOpenFilesDialog(
                             frame_.hwnd(), L"NC 프로그램 열기 (여러 개 선택 가능)",
                             L"NC 파일 (*.nc;*.tap;*.cnc;*.txt;*.h)\0*.nc;*.tap;*.cnc;*.txt;*.h\0모든 파일 (*.*)\0*.*\0"),
                         true);
            break;
        case kCmdCloseAllPrograms:
            if (programJob_) break;
            if (job_ && !quietJob() && job_->kind != JobKind::OpenDesign) break;
            closeAllPrograms();
            break;
        case kCmdRunVerification:
            // 단축키로 들어온 경우. NC 프로그램을 여는 중이면 다 연 뒤에 검증한다.
            if (!design_ || (programs_.empty() && !programJob_) || pendingDesign_) break;
            if (job_ && !quietJob()) break;
            // 백그라운드 준비 중이면 그것이 끝나는 대로 검증한다. 이때부터 진행 판이 보인다.
            runVerificationWhenReady(true);
            break;
        case kCmdCancelLoad:
            // 작업 스레드가 다음 확인 때 보고 그만둔다.
            // NC 프로그램을 여는 중이고 다른 작업은 백그라운드 준비뿐이면, 화면에 보이는 NC 열기만 그만둔다.
            if (job_ && !(programJob_ && quietJob())) job_->cancel = true;
            if (programJob_) programJob_->cancel = true;
            pendingVerify_.reset();
            updateUi();
            break;
        case kCmdAbout:
            showAbout();
            break;
        case kCmdFitAll:     fitView(); break;
        case kCmdViewIso:    setStandardView(StandardView::Iso); break;
        case kCmdViewTop:    setStandardView(StandardView::Top); break;
        case kCmdViewBottom: setStandardView(StandardView::Bottom); break;
        case kCmdViewFront:  setStandardView(StandardView::Front); break;
        case kCmdViewBack:   setStandardView(StandardView::Back); break;
        case kCmdViewLeft:   setStandardView(StandardView::Left); break;
        case kCmdViewRight:  setStandardView(StandardView::Right); break;
        case kCmdShowDesign:
            showDesign_ = !showDesign_;
            updateUi();
            break;
        case kCmdShowResult:
            showResult_ = !showResult_;
            updateUi();
            break;
        case kCmdResultOnDesign:
            if (!result_ || !design_) break; // 단축키로 들어온 경우
            showOnDesign_ = !showOnDesign_;
            try {
                updateColorMap();
            } catch (...) {
                showOnDesign_ = false; // 색 지도를 올리지 못했으면 가공 후 형상에 표시하는 쪽으로 되돌린다
                updateUi();
                throw;
            }
            updateUi();
            break;
        case kCmdShowLabels:
            showLabels_ = !showLabels_;
            updateUi();
            break;
        case kCmdShowCode:
            showCode_ = !showCode_;
            frame_.showCodePanel(showCode_);
            updateUi();
            break;
        case kCmdToolpathShowAll:
        case kCmdToolpathHideAll:
            for (Program& program : programs_) program.visible = (id == kCmdToolpathShowAll);
            updateUi();
            break;
        default:
            // 툴패스 하나 보이기/숨기기
            if (id >= kCmdToolpathFirst && id <= kCmdToolpathLast) {
                const std::size_t index = static_cast<std::size_t>(id - kCmdToolpathFirst);
                if (index < programs_.size()) {
                    programs_[index].visible = !programs_[index].visible;
                    updateUi();
                }
            }
            break;
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        MessageBoxW(frame_.hwnd(), widen(e.what()).c_str(), L"Dure Viewer", MB_OK | MB_ICONERROR);
    }
}

void ViewerApp::openDesign(const std::filesystem::path& path) {
    if (job_) {
        if (!quietJob()) throw std::runtime_error("another job is still running");
        // 백그라운드 준비는 그만두게 한다. 작업 스레드가 끝나면 update()가 이 파일을 연다.
        job_->cancel = true;
        pendingDesign_ = path;
        updateUi();
        return;
    }

    // STEP, IGES는 곡면을 삼각형으로 나누므로 큰 파일은 오래 걸린다.
    // 창이 멈추지 않도록 다른 스레드에서 읽고, 주 스레드는 매 프레임 update()로 끝났는지 본다.
    auto job = std::make_unique<Job>();
    job->kind = JobKind::OpenDesign;
    job->label = path.filename().wstring();
    job->path = path;
    startJob(job_, std::move(job), openDesignWork);
}

void ViewerApp::startPrepare() {
    if (!design_ || job_) return;
    if (design_->heights && design_->heights->map.cell == settings_.cell) return; // 이미 준비되어 있다

    auto job = std::make_unique<Job>();
    job->kind = JobKind::Prepare;
    job->label = designPath_.filename().wstring();
    job->model = design_->model; // 형상은 함께 가리키므로 복사 비용이 없다
    job->heights = design_->heights;
    job->settings = settings_;
    startJob(job_, std::move(job), prepareWork);
}

void ViewerApp::startVerification(bool showDialog) {
    if (!design_ || programs_.empty()) throw std::runtime_error("open a design and an NC program first");
    if (job_ || programJob_) throw std::runtime_error("another job is still running");

    // 작업 스레드가 쓸 값을 모두 복사해 넘긴다. 형상과 설계 높이는 함께 가리키므로 복사 비용이 없다.
    auto job = std::make_unique<Job>();
    job->kind = JobKind::Verify;
    job->label = designPath_.filename().wstring();
    job->showDialog = showDialog;
    job->model = design_->model;
    job->heights = design_->heights;
    job->program = combinedProgram();
    job->settings = settings_;
    job->bottomZ = design_->bounds.min.z;
    const bool prepared = job->heights && job->heights->map.cell == settings_.cell;
    job->stage = prepared ? kStageVerify : static_cast<int>(cad::LoadStage::ReadFile);
    startJob(job_, std::move(job), verifyWork);
}

void ViewerApp::runVerificationWhenReady(bool showDialog) {
    if (job_ || programJob_) {
        pendingVerify_ = showDialog;
        updateUi();
    } else {
        startVerification(showDialog);
    }
}

void ViewerApp::update() {
    // 끝난 작업의 결과를 받는다. NC 프로그램 읽기를 먼저 받아야, 함께 끝난 설계 형상 읽기가
    // 요청해 둔 검증을 바로 시작할 수 있다.
    for (std::unique_ptr<Job>* slot : { &programJob_, &job_ }) {
        if (!*slot || !(*slot)->done) continue;
        (*slot)->worker.join();
        // 아래에서 메시지 상자를 띄우기 전에 먼저 비워, 작업 중 상태를 끝낸다.
        const std::unique_ptr<Job> job = std::move(*slot);
        try {
            switch (job->kind) {
            case JobKind::OpenDesign:   finishOpenDesign(*job); break;
            case JobKind::Prepare:      finishPrepare(*job); break;
            case JobKind::Verify:       finishVerify(*job); break;
            case JobKind::OpenPrograms: finishOpenPrograms(*job); break;
            }
        } catch (const std::exception& e) {
            updateUi();
            std::fprintf(stderr, "error: %s\n", e.what());
            MessageBoxW(frame_.hwnd(), widen(e.what()).c_str(), L"Dure Viewer", MB_OK | MB_ICONERROR);
        }
    }

    // 백그라운드 준비를 그만두게 하고 기다리던 설계 형상이 있으면 이제 연다.
    if (!job_ && pendingDesign_) {
        const std::filesystem::path path = *pendingDesign_;
        pendingDesign_.reset();
        openDesign(path);
    }
}

void ViewerApp::finishOpenDesign(Job& job) {
    const std::optional<bool> verify = pendingVerify_;
    pendingVerify_.reset();

    if (job.canceled) {
        std::printf("design: canceled %s\n", job.path.string().c_str());
        updateUi(); // 기존에 열려 있던 형상은 그대로 둔다
        return;
    }
    if (!job.error.empty()) throw std::runtime_error(job.error); // 기존 상태를 그대로 둔다

    // 설계 형상의 GPU 버퍼를 새것으로 바꾼다. 이 버퍼는 다른 설계를 열 때까지 그대로 둔다.
    // 정점을 이웃 삼각형과 함께 쓰는 형상이라 면 법선은 그릴 때 구한다 (buildDesignMesh 참고).
    const int newMeshId = renderer_.createMesh(job.display.vertices, job.display.indices, false, true);
    job.display = MeshData{}; // GPU로 올렸으므로 CPU 쪽 사본은 버린다
    renderer_.destroyMesh(designMeshId_);
    designMeshId_ = newMeshId;

    design_ = std::move(job.design);
    designPath_ = job.path;
    clearResult(); // 입력이 바뀌었으므로 이전 결과는 버린다
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - job.started).count();
    std::printf("design: %s (%zu display triangles, %.1f s%s)\n", job.path.string().c_str(),
                design_->displayTriangles, seconds, design_->model.fromCache() ? ", from cache" : "");
    showDesign_ = true; // 새로 연 형상은 보이게 한다
    fitView();
    updateUi();

    // 형상이 화면에 보였으니, 사용자가 살펴보거나 NC 프로그램을 여는 동안 검증 준비를 미리 해 둔다.
    // 검증을 요청해 둔 경우(--verify)에는 준비와 검증을 한 작업으로 바로 시작한다.
    // 다만 NC 프로그램을 아직 여는 중이면 요청을 그대로 두고 준비만 시작한다 (다 열면 finishOpenPrograms가 검증한다).
    if (verify && programJob_) {
        pendingVerify_ = verify;
        startPrepare();
    } else if (verify && !programs_.empty()) {
        startVerification(*verify);
    } else {
        startPrepare();
    }
}

void ViewerApp::finishPrepare(Job& job) {
    const std::optional<bool> verify = pendingVerify_;
    pendingVerify_.reset();

    if (job.canceled) {
        std::printf("prepare: canceled\n");
        updateUi(); // 다시 시작하지 않는다. 검증을 실행하면 그때 준비한다
        return;
    }
    if (!job.error.empty()) {
        // 사용자가 기다리던 경우에만 메시지 상자로 알린다. 아니면 검증을 실행할 때 다시 시도하고 그때 알린다.
        if (verify) throw std::runtime_error(job.error);
        std::fprintf(stderr, "prepare: %s\n", job.error.c_str());
        updateUi();
        return;
    }

    if (design_) design_->heights = job.heights;
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - job.started).count();
    std::printf("prepare: %zu triangles, grid %d x %d, %.1f s%s\n", job.heights->triangles,
                job.heights->map.nx, job.heights->map.ny, seconds,
                job.heights->fromCache ? ", from cache" : "");
    updateUi();

    // NC 프로그램을 아직 여는 중이면 요청을 그대로 둔다 (다 열면 finishOpenPrograms가 검증한다).
    if (verify && programJob_) {
        pendingVerify_ = verify;
        updateUi();
    } else if (verify && design_ && !programs_.empty()) {
        startVerification(*verify);
    }
}

void ViewerApp::finishVerify(Job& job) {
    // 설계 높이는 취소하거나 실패했더라도 만들어졌으면 보관해, 다음 검증에서 다시 쓴다.
    if (design_ && job.heights) design_->heights = job.heights;

    if (job.canceled) {
        std::printf("verification: canceled\n");
        updateUi();
        return;
    }
    if (!job.error.empty()) throw std::runtime_error(job.error);

    const VerifyResult& r = *job.result;
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - job.started).count();
    std::printf("verification: %zu triangles, grid %d x %d, gouge regions %zu, excess regions %zu, %.1f s\n",
                job.heights->triangles, r.cut.nx, r.cut.ny, r.gouges.size(), r.excess.size(),
                seconds);
    for (const verify::Region& g : r.gouges) {
        std::printf("  gouge %+.3f mm at X%.3f Y%.3f Z%.3f, NC line %ls\n",
                    g.deviation, g.x, g.y, g.z, lineName(g.line).c_str());
    }
    if (!r.excess.empty()) {
        std::printf("  max excess %+.3f mm at X%.3f Y%.3f\n",
                    r.excess.front().deviation, r.excess.front().x, r.excess.front().y);
    }

    // 이전 결과의 화면 형상을 먼저 내린 뒤(GPU 메모리를 겹쳐 쓰지 않게) 새 결과를 올린다.
    // 정점은 작업 스레드가 만들어 두었다. ResultView는 result_ 안의 격자를 가리키므로 result_를 먼저 채운다.
    clearResult();
    result_ = std::move(*job.result);
    resultView_ = std::make_unique<ResultView>(renderer_, result_->cut, result_->deviation,
                                               std::move(job.resultView));
    showResult_ = true; // 새 결과는 보이게 한다
    try {
        updateColorMap(); // 설계 형상에 표시하는 중이면 새 결과의 색 지도를 올린다
    } catch (const std::exception& e) {
        showOnDesign_ = false;
        std::fprintf(stderr, "color map: %s\n", e.what());
    }
    // 가장 큰 과삭을 미리 골라, NC 코드 패널이 바로 그 줄을 보여 주게 한다.
    if (!result_->gouges.empty()) {
        const verify::Region& g = result_->gouges.front();
        select(Selection{ geom::Vec3(g.x, g.y, g.z), g.deviation, verify::CellClass::Gouge, g.line });
    }
    updateUi();
    if (job.showDialog) showResultDialog();
}

void ViewerApp::openPrograms(const std::vector<std::filesystem::path>& paths, bool interactive) {
    if (paths.empty()) return;
    if (programJob_) throw std::runtime_error("NC programs are still being opened");
    if (job_ && !quietJob() && job_->kind != JobKind::OpenDesign) {
        throw std::runtime_error("verification is still running");
    }

    // 큰 프로그램은 읽고 해석하는 데 몇 초가 걸린다. 창이 멈추지 않도록 다른 스레드에서 읽는다.
    auto job = std::make_unique<Job>();
    job->kind = JobKind::OpenPrograms;
    job->paths = paths;
    job->showDialog = interactive;
    job->stage = kStageNcRead;
    startJob(programJob_, std::move(job), openProgramsWork);
}

void ViewerApp::finishOpenPrograms(Job& job) {
    if (job.canceled) {
        std::printf("program: canceled\n");
        if (!job_) pendingVerify_.reset();
        updateUi(); // 이미 열려 있던 프로그램들은 그대로 둔다
        return;
    }
    std::string errors = job.fileErrors;
    if (!job.error.empty()) errors += std::string(errors.empty() ? "" : "\n") + job.error;

    // 읽어 온 프로그램을 목록에 넣고 툴패스 선을 GPU로 올린다.
    std::vector<std::filesystem::path> opened;
    for (LoadedProgram& item : job.loaded) {
        Program& program = item.program;
        const auto same = std::find_if(programs_.begin(), programs_.end(),
                                       [&](const Program& p) { return p.path == program.path; });
        if (same == programs_.end()
            && programs_.size() > static_cast<std::size_t>(kCmdToolpathLast - kCmdToolpathFirst)) {
            errors += std::string(errors.empty() ? "" : "\n") + "too many NC programs are open: "
                      + program.path.string();
            continue;
        }
        if (!item.lines.vertices.empty()) {
            program.meshId = renderer_.createMesh(item.lines.vertices, item.lines.indices, true);
        }
        item.lines = MeshData{}; // GPU로 올렸으므로 CPU 쪽 사본은 버린다
        opened.push_back(program.path);
        if (same != programs_.end()) {
            // 이미 열린 파일이면 그 자리(가공 순서)와 보이기 상태를 지킨 채 내용만 바꾼다.
            program.visible = same->visible;
            renderer_.destroyMesh(same->meshId);
            *same = std::move(program);
        } else {
            programs_.push_back(std::move(program));
        }
    }
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - job.started).count();
    std::printf("programs: %zu opened, %.1f s\n", opened.size(), seconds);
    if (!opened.empty()) programsChanged();
    else updateUi();

    // 여는 동안 검증을 요청받았으면 이제 시작한다. 설계 형상을 읽거나 준비하는 중이면 그 작업이 끝날 때 시작된다.
    if (pendingVerify_ && !job_) {
        const bool showDialog = *pendingVerify_;
        pendingVerify_.reset();
        if (design_ && !programs_.empty()) startVerification(showDialog);
        else updateUi();
    }

    // 메뉴로 열었으면 해석 경고와 오류를 메시지 상자로 알린다. 명령줄로 열었으면 콘솔에만 적는다.
    if (job.showDialog) showProgramWarnings(opened);
    if (!errors.empty()) {
        if (job.showDialog) throw std::runtime_error(errors); // update()가 메시지 상자로 보여 준다
        std::fprintf(stderr, "error: %s\n", errors.c_str());
    }
}

void ViewerApp::closeAllPrograms() {
    for (Program& program : programs_) renderer_.destroyMesh(program.meshId);
    programs_.clear();
    programsChanged();
}

void ViewerApp::programsChanged() {
    clearResult(); // 입력이 바뀌었으므로 이전 결과는 버린다

    std::uint32_t lineBase = 0;
    for (std::size_t i = 0; i < programs_.size(); ++i) {
        Program& program = programs_[i];
        // 줄 번호 기준: 앞 프로그램들의 줄 번호 범위 다음부터 시작한다.
        program.lineBase = lineBase;
        std::uint32_t maxLine = 0;
        for (const nc::Segment& seg : program.parsed.program.segments) maxLine = (std::max)(maxLine, seg.line);
        lineBase += maxLine + 1;
    }

    // NC 코드 패널의 문서 목록도 같은 순서로 맞춘다.
    std::vector<CodeDocument> documents;
    for (const Program& program : programs_) {
        // 줄마다 그 줄이 만든 이동의 종류를 적어 준다. 패널이 줄 번호 옆에 툴패스 선과 같은 색 띠를 칠한다.
        // 한 줄이 구간을 여럿 만들면(원호를 나눈 직선들) 종류가 모두 같다. 섞여 있다면 가공 이송으로 적는다.
        std::vector<CodeLineKind> kinds;
        for (const nc::Segment& seg : program.parsed.program.segments) {
            if (seg.line == 0) continue;
            if (kinds.size() < seg.line) kinds.resize(seg.line, CodeLineKind::None);
            CodeLineKind& kind = kinds[seg.line - 1];
            if (seg.type != nc::MoveType::Rapid) kind = CodeLineKind::Feed;
            else if (kind == CodeLineKind::None) kind = CodeLineKind::Rapid;
        }
        documents.push_back(CodeDocument{ program.path.filename().wstring(), program.text, std::move(kinds) });
    }
    frame_.codePanel().setDocuments(std::move(documents));

    // 설계 형상이 없을 때는 툴패스가 화면에 들어오게 맞춘다. 있으면 보던 화면을 그대로 둔다.
    if (!design_) fitView();
    updateUi();
}

nc::NcProgram ViewerApp::combinedProgram() const {
    nc::NcProgram all;
    std::size_t count = 0;
    for (const Program& program : programs_) count += program.parsed.program.segments.size();
    all.segments.reserve(count);
    for (const Program& program : programs_) {
        for (nc::Segment seg : program.parsed.program.segments) {
            seg.line += program.lineBase;
            all.segments.push_back(seg);
        }
    }
    return all;
}

bool ViewerApp::locateLine(std::uint32_t line, std::size_t& index, std::uint32_t& local) const {
    if (line == 0) return false;
    // 줄 번호 기준이 line보다 작은 마지막 프로그램이 그 줄의 주인이다.
    for (std::size_t i = programs_.size(); i-- > 0;) {
        if (line <= programs_[i].lineBase) continue;
        index = i;
        local = line - programs_[i].lineBase;
        return true;
    }
    return false;
}

std::wstring ViewerApp::lineName(std::uint32_t line) const {
    std::size_t index = 0;
    std::uint32_t local = 0;
    if (!locateLine(line, index, local)) return L"미절삭";
    const std::wstring number = L"N" + std::to_wstring(local);
    if (programs_.size() == 1) return number;
    return programs_[index].path.filename().wstring() + L" " + number;
}

void ViewerApp::select(const Selection& selection) {
    selection_ = selection;
    std::size_t index = 0;
    std::uint32_t local = 0;
    selectedLine_ = 0;
    selectedPath_.clear();
    if (locateLine(selection.line, index, local)) {
        frame_.codePanel().show(index, local);
        // 그 줄이 만든 구간을 모아 둔다 (화면에서 강조한다). 원호를 나눈 줄은 구간이 여럿이다.
        selectedProgram_ = index;
        selectedLine_ = local;
        for (const nc::Segment& seg : programs_[index].parsed.program.segments) {
            if (seg.line != local) continue;
            selectedPath_.push_back(seg);
            if (selectedPath_.size() >= kMaxSelectedSegments) break;
        }
    } else {
        frame_.codePanel().clearHighlight(); // 절삭되지 않은 자리
    }
    std::printf("pick: X%.3f Y%.3f Z%.3f, deviation %+.3f mm, NC line %u\n", selection.position.x,
                selection.position.y, selection.position.z, selection.deviation, local);
}

void ViewerApp::clearSelection() {
    selection_.reset();
    selectedLine_ = 0;
    selectedPath_.clear();
    frame_.codePanel().clearHighlight();
}

void ViewerApp::pick(int px, int py, int w, int h) {
    if (!result_ || !showResult_ || h <= 0) return;
    const VerifyResult& r = *result_;

    // 1. 레이블이 붙은 위치(과삭 영역, 가장 큰 미삭) 가까이를 눌렀으면 그 위치를 고른다.
    //    영역에서 편차가 가장 큰 한 점이라, 형상 위에서 정확히 짚기 어렵기 때문이다.
    {
        const verify::Region* best = nullptr;
        verify::CellClass bestClass = verify::CellClass::Gouge;
        double bestDistance = kPickRadiusPixels;
        const auto consider = [&](const verify::Region& region, verify::CellClass cls) {
            double sx = 0.0, sy = 0.0;
            camera_.project(geom::Vec3(region.x, region.y, shownZ(region.z, region.deviation)), w, h, sx, sy);
            const double distance = std::hypot(sx - px, sy - py);
            if (distance > bestDistance) return;
            best = &region;
            bestClass = cls;
            bestDistance = distance;
        };
        // 레이블을 꺼 두었으면 보이지 않는 위치가 대신 골라지지 않게, 형상 위의 점만 고른다.
        for (std::size_t i = 0; showLabels_ && i < r.gouges.size() && i < kMaxGougeLabels; ++i) {
            consider(r.gouges[i], verify::CellClass::Gouge);
        }
        if (showLabels_ && !r.excess.empty()) consider(r.excess.front(), verify::CellClass::Excess);
        if (best) {
            select(Selection{ geom::Vec3(best->x, best->y, best->z), best->deviation, bestClass, best->line });
            return;
        }
    }

    // 2. 형상 위의 점: 누른 픽셀을 지나 보는 방향으로 뻗은 직선이 가공 후 형상(덱셀 면)과 처음 만나는 격자점.
    //    평행 투영이라 직선은 모두 보는 방향과 나란하다. 직선 위의 점 = p0 + toEye * s (s가 클수록 보는 사람 쪽).
    const geom::Vec3 e = camera_.toEye();
    if (e.z <= 1e-6) { // 옆이나 아래에서 보면 위를 향한 덱셀 면이 보이지 않는다
        clearSelection();
        return;
    }
    const double mmPerPixel = camera_.viewHeight / h;
    const geom::Vec3 p0 = camera_.target + camera_.right() * ((px - w * 0.5) * mmPerPixel)
                                         - camera_.up() * ((py - h * 0.5) * mmPerPixel);
    const zmap::ZMap& cut = r.cut;
    const auto cellAt = [&cut](double x, double y, int& ix, int& iy) {
        ix = static_cast<int>(std::lround((x - cut.originX) / cut.cell));
        iy = static_cast<int>(std::lround((y - cut.originY) / cut.cell));
        return ix >= 0 && iy >= 0 && ix < cut.nx && iy < cut.ny;
    };

    int hitX = -1, hitY = -1;
    const double exy = std::hypot(e.x, e.y);
    if (exy < 1e-9) {
        // 위에서 똑바로 내려다볼 때: 바로 아래의 격자점
        int ix = 0, iy = 0;
        if (cellAt(p0.x, p0.y, ix, iy)) { hitX = ix; hitY = iy; }
    } else {
        // 직선이 격자의 XY 범위 안에 있는 s 구간을 구하고, 보는 사람 쪽(s가 큰 쪽)에서부터 반 칸씩 내려가며
        // 직선의 높이가 그 자리의 가공 후 Z 이하가 되는 첫 격자점을 찾는다.
        double sMin = -1e300, sMax = 1e300;
        const auto clip = [&](double origin, double direction, double lo, double hi) {
            if (std::fabs(direction) < 1e-12) {
                if (origin < lo || origin > hi) sMin = 1.0, sMax = 0.0; // 범위 밖을 나란히 지난다
                return;
            }
            const double a = (lo - origin) / direction, b = (hi - origin) / direction;
            sMin = (std::max)(sMin, (std::min)(a, b));
            sMax = (std::min)(sMax, (std::max)(a, b));
        };
        const double half = cut.cell * 0.5;
        clip(p0.x, e.x, cut.x(0) - half, cut.x(cut.nx - 1) + half);
        clip(p0.y, e.y, cut.y(0) - half, cut.y(cut.ny - 1) + half);
        const double step = half / exy;
        for (double s = sMax; s >= sMin; s -= step) {
            int ix = 0, iy = 0;
            if (!cellAt(p0.x + e.x * s, p0.y + e.y * s, ix, iy)) continue;
            // 화면에 보이는 면과 만나는 곳을 찾는다 (설계 형상에 표시하는 중이면 설계 높이).
            const std::size_t cell = cut.index(ix, iy);
            if (p0.z + e.z * s <= shownZ(cut.z[cell], r.deviation.deviation[cell])) {
                hitX = ix;
                hitY = iy;
                break;
            }
        }
    }
    if (hitX < 0) {
        clearSelection(); // 형상 밖을 눌렀다
        return;
    }
    const std::size_t index = cut.index(hitX, hitY);
    select(Selection{ geom::Vec3(cut.x(hitX), cut.y(hitY), cut.z[index]), r.deviation.deviation[index],
                      r.deviation.cls[index], cut.line[index] });
}

void ViewerApp::setStandardView(StandardView view) {
    camera_.setStandard(view);
    fitView();
}

void ViewerApp::fitView() {
    // 설계 형상과 보이는 툴패스를 모두 담는다. (검증 결과는 설계 형상과 같은 자리에 있다.)
    geom::Aabb bounds;
    if (design_) {
        bounds.expand(design_->bounds.min);
        bounds.expand(design_->bounds.max);
    }
    for (const Program& program : programs_) {
        if (!program.visible || !program.bounds.valid()) continue;
        bounds.expand(program.bounds.min);
        bounds.expand(program.bounds.max);
    }
    camera_.fit(bounds); // 아무것도 없으면 그대로 둔다
}

void ViewerApp::updateUi() {
    const bool opening = job_ && job_->kind == JobKind::OpenDesign;
    const bool preparing = quietJob(); // 백그라운드 준비: 사용자가 기다리지 않는다
    const bool verifying = job_ && !preparing && job_->kind != JobKind::OpenDesign;

    // 제목: 열린 파일 이름
    std::wstring title = L"Dure Viewer";
    if (!designPath_.empty()) title += L" - " + designPath_.filename().wstring();
    if (!programs_.empty()) {
        title += L" + " + programs_.front().path.filename().wstring();
        if (programs_.size() > 1) title += format(L" 외 %zu개", programs_.size() - 1);
    }
    frame_.setTitle(title);

    // 상태 표시줄 1: 설계 형상
    if (opening) {
        frame_.setStatus(kStatusDesign, L"설계: 여는 중 - " + job_->label);
    } else if (design_) {
        const geom::Vec3 size = design_->bounds.size();
        frame_.setStatus(kStatusDesign, format(L"설계: %.1f x %.1f x %.1f mm, 화면 삼각형 %zu개",
                                               size.x, size.y, size.z, design_->displayTriangles));
    } else {
        frame_.setStatus(kStatusDesign, L"설계: 없음 (Ctrl+O)");
    }

    // 상태 표시줄 2: NC 프로그램 (여러 개면 합계)
    if (programJob_) {
        const std::size_t index = (std::min)(static_cast<std::size_t>(programJob_->fileIndex.load()),
                                             programJob_->paths.size() - 1);
        frame_.setStatus(kStatusProgram, L"NC: 여는 중 - " + programJob_->paths[index].filename().wstring());
    } else if (!programs_.empty()) {
        std::size_t segments = 0, warnings = 0;
        double cutLength = 0.0;
        for (const Program& program : programs_) {
            segments += program.parsed.program.segments.size();
            warnings += program.parsed.warnings.size();
            cutLength += program.parsed.program.cutLength();
        }
        std::wstring kind = L"NC";
        if (programs_.size() > 1) {
            kind = format(L"NC %zu개", programs_.size());
        } else if (programs_.front().parsed.format == nc::NcFormat::Heidenhain) {
            kind = L"NC(하이덴하인)";
        }
        frame_.setStatus(kStatusProgram, format(L"%ls: 구간 %zu개, 절삭 %.1f mm, 경고 %zu건",
                                                kind.c_str(), segments, cutLength, warnings));
    } else {
        frame_.setStatus(kStatusProgram, L"NC: 없음 (Ctrl+Shift+O)");
    }

    // 상태 표시줄 3: 검증 결과
    if (result_) {
        std::wstring text = format(L"과삭 %zu곳", result_->gouges.size());
        if (!result_->gouges.empty()) {
            const verify::Region& g = result_->gouges.front();
            text += format(L" (최대 %+.3f mm, X%.3f Y%.3f, %ls)", g.deviation, g.x, g.y,
                           lineName(g.line).c_str());
        }
        if (!result_->excess.empty()) {
            text += format(L" / 미삭 최대 %+.3f mm", result_->excess.front().deviation);
        }
        frame_.setStatus(kStatusResult, text);
    } else if (verifying) {
        frame_.setStatus(kStatusResult, L"검증하는 중");
    } else if (preparing) {
        frame_.setStatus(kStatusResult, !programs_.empty() ? L"검증 준비 중 (F5: 준비가 끝나는 대로 검증)"
                                                           : L"검증 준비 중");
    } else if (design_ && !programs_.empty() && !job_ && !programJob_) {
        frame_.setStatus(kStatusResult, L"검증 준비됨 (F5)");
    } else {
        frame_.setStatus(kStatusResult, L"");
    }

    // 읽기나 검증 중에는 설계 형상 열기와 검증을 막는다. 검증 중에는 NC 프로그램 열기도 막는다.
    // 백그라운드 준비 중에는 아무것도 막지 않는다. 화면 조작은 언제나 된다.
    const bool idle = !job_ || preparing;
    frame_.enableCommand(kCmdOpenDesign, idle);
    // NC 프로그램을 여는 중에는 또 열거나 닫지 못한다. 검증은 요청할 수 있고, 다 연 뒤에 시작된다.
    frame_.enableCommand(kCmdOpenProgram, !verifying && !programJob_);
    frame_.enableCommand(kCmdCloseAllPrograms, !verifying && !programJob_ && !programs_.empty());
    frame_.enableCommand(kCmdRunVerification, design_.has_value() && (!programs_.empty() || programJob_)
                                                  && idle && !pendingDesign_);

    // 보기 툴바와 보기 메뉴: 켜짐/꺼짐 표시와 툴패스 목록
    frame_.enableCommand(kCmdShowDesign, design_.has_value());
    frame_.enableCommand(kCmdShowResult, result_.has_value());
    frame_.checkCommand(kCmdShowDesign, design_.has_value() && showDesign_);
    frame_.checkCommand(kCmdShowResult, result_.has_value() && showResult_);
    frame_.enableCommand(kCmdResultOnDesign, result_.has_value() && design_.has_value());
    frame_.checkCommand(kCmdResultOnDesign, result_.has_value() && showOnDesign_);
    frame_.enableCommand(kCmdShowLabels, result_.has_value());
    frame_.checkCommand(kCmdShowLabels, result_.has_value() && showLabels_);
    frame_.checkCommand(kCmdShowCode, showCode_);
    std::vector<ToolpathItem> items;
    for (const Program& program : programs_) {
        items.push_back(ToolpathItem{ program.path.filename().wstring(), program.visible });
    }
    frame_.setToolpathItems(std::move(items));
}

void ViewerApp::showProgramWarnings(const std::vector<std::filesystem::path>& paths) {
    // 방금 연 프로그램들의 경고를 모은다. 여러 파일이면 파일 이름을 앞에 붙인다.
    std::vector<std::wstring> lines;
    for (const Program& program : programs_) {
        if (std::find(paths.begin(), paths.end(), program.path) == paths.end()) continue;
        for (const std::string& w : program.parsed.warnings) {
            std::wstring line = widen(w.c_str());
            if (paths.size() > 1) line = program.path.filename().wstring() + L": " + line;
            lines.push_back(std::move(line));
        }
    }
    if (lines.empty()) return;

    std::wstring text = L"NC 프로그램에 해석하지 못한 내용이 있습니다.\n"
                        L"아래 항목에 해당하는 부분은 검증 결과가 실제 가공과 다를 수 있습니다.\n\n";
    const std::size_t shown = (std::min)(lines.size(), static_cast<std::size_t>(10));
    for (std::size_t i = 0; i < shown; ++i) text += L"  " + lines[i] + L"\n";
    if (lines.size() > shown) text += format(L"  ... 외 %zu건\n", lines.size() - shown);

    MessageBoxW(frame_.hwnd(), text.c_str(), L"NC 프로그램 경고", MB_OK | MB_ICONWARNING);
}

void ViewerApp::showResultDialog() {
    if (!result_) return;
    const VerifyResult& r = *result_;

    std::wstring text = format(
        L"공구: 볼 엔드밀 지름 %.3f mm\n격자 간격 %.3f mm, 공차 %.3f mm, 소재 여유량 %.3f mm\n",
        settings_.toolDiameter, settings_.cell, settings_.tolerance, settings_.stock);
    if (programs_.size() > 1) {
        text += format(L"NC 프로그램 %zu개를 연 순서대로 가공 (모두 같은 공구)\n", programs_.size());
    }
    text += L"\n";

    text += format(L"과삭 영역: %zu곳\n", r.gouges.size());
    const std::size_t shown = (std::min)(r.gouges.size(), static_cast<std::size_t>(10));
    for (std::size_t i = 0; i < shown; ++i) {
        const verify::Region& g = r.gouges[i];
        text += format(L"  %zu. %+.3f mm, X%.3f Y%.3f Z%.3f, %ls\n",
                       i + 1, g.deviation, g.x, g.y, g.z, lineName(g.line).c_str());
    }
    if (r.gouges.size() > shown) text += format(L"  ... 외 %zu곳\n", r.gouges.size() - shown);

    if (r.excess.empty()) {
        text += L"\n미삭: 없음";
    } else {
        const verify::Region& e = r.excess.front();
        text += format(L"\n미삭 영역: %zu곳, 최대 %+.3f mm (X%.3f Y%.3f)",
                       r.excess.size(), e.deviation, e.x, e.y);
    }

    MessageBoxW(frame_.hwnd(), text.c_str(), L"검증 결과",
                MB_OK | (r.gouges.empty() ? MB_ICONINFORMATION : MB_ICONWARNING));
}

void ViewerApp::showAbout() {
    const std::wstring text = L"Dure Viewer\n3축 가공 검증 뷰어\n\n그래픽 장치: " + widen(gpuName_.c_str());
    MessageBoxW(frame_.hwnd(), text.c_str(), L"Dure Viewer 정보", MB_OK | MB_ICONINFORMATION);
}

} // namespace dure::viewer

// ---------------------------------------------------------------------------
// 화면 구성
// ---------------------------------------------------------------------------

namespace dure::viewer {

void ViewerApp::clearResult() {
    clearSelection();
    resultView_.reset(); // result_의 격자를 읽는 쪽을 먼저 없앤다
    result_.reset();
    renderer_.clearColorMap();
}

void ViewerApp::updateColorMap() {
    if (!showOnDesign_ || !result_ || renderer_.hasColorMap()) return;
    const VerifyResult& r = *result_;
    // 색의 진하기 기준은 가공 후 형상에 표시할 때와 같다: 가장 큰 미삭과 과삭.
    const double maxExcess = r.excess.empty() ? 0.0 : r.excess.front().deviation;
    const double maxGouge = r.gouges.empty() ? 0.0 : -r.gouges.front().deviation;
    renderer_.setColorMap(buildDeviationColorMap(r.deviation, r.cut, maxExcess, maxGouge, renderer_.maxTextureSize()));
}

void ViewerApp::applyInput(const ViewInput& in, int viewportHeight) {
    if (in.panX != 0.0 || in.panY != 0.0) camera_.pan(in.panX, in.panY, viewportHeight);
    if (in.rotateX != 0.0 || in.rotateY != 0.0) camera_.rotate(in.rotateX, in.rotateY);
    if (in.zoomY != 0.0) camera_.zoom(std::exp(in.zoomY * 0.01));   // 위로 끌면 확대
    if (in.wheel != 0.0) camera_.zoom(std::pow(0.9, in.wheel));     // 앞으로 굴리면 확대
}

void ViewerApp::buildOverlay(int w, int h) {
    // 색 모음
    const Color kBgTop{ 0.17f, 0.21f, 0.28f, 1.0f };
    const Color kBgBottom{ 0.05f, 0.06f, 0.08f, 1.0f };
    const Color kPanel{ 0.06f, 0.08f, 0.11f, 0.84f };
    const Color kPanelEdge{ 1.0f, 1.0f, 1.0f, 0.10f };
    const Color kText{ 0.93f, 0.95f, 0.97f, 1.0f };
    const Color kTextDim{ 0.62f, 0.68f, 0.76f, 1.0f };
    const Color kGouge{ 1.00f, 0.45f, 0.35f, 1.0f };
    const Color kExcess{ 0.45f, 0.70f, 1.00f, 1.0f };
    const Color kInTolerance{ 0.50f, 0.85f, 0.50f, 1.0f };
    const Color kSelected{ 1.00f, 0.89f, 0.43f, 1.0f }; // 고른 위치의 테두리 (NC 코드 패널의 강조 색과 같다)

    // 테두리가 있는 반투명 판
    const auto panel = [&](double x, double y, double pw, double ph) {
        overlay_.rect(x - 1, y - 1, pw + 2, ph + 2, kPanelEdge);
        overlay_.rect(x, y, pw, ph, kPanel);
    };

    overlay_.begin(w, h);

    // 0. 배경: 위에서 아래로 어두워지는 그라데이션 (3차원 형상 뒤에 그려진다)
    overlay_.gradientRect(0, 0, w, h, kBgTop, kBgBottom);
    overlay_.endBackground();

    // 1. 오른쪽 아래의 방향 표시: 현재 보는 방향에서 X, Y, Z가 어디를 향하는지 보여 준다.
    //    원점 표시(1-1)와 같은 흰 선이고 더 작다. 화면 안쪽(보는 사람에게서 멀어지는 쪽)을 향하는 축은 흐리게 그린다.
    {
        const double cx = w - 52.0, cy = h - 52.0, len = 26.0;
        const geom::Vec3 r = camera_.right(), u = camera_.up(), e = camera_.toEye();
        const geom::Vec3 axes[3] = { geom::Vec3(1, 0, 0), geom::Vec3(0, 1, 0), geom::Vec3(0, 0, 1) };
        const wchar_t* names[3] = { L"X", L"Y", L"Z" };
        const Color kHalo{ 0.02f, 0.03f, 0.05f, 0.45f };
        for (int pass = 0; pass < 2; ++pass) { // 0: 어두운 테두리, 1: 흰 선과 글자
            for (int i = 0; i < 3; ++i) {
                const double sx = geom::dot(axes[i], r), sy = -geom::dot(axes[i], u);
                const bool away = geom::dot(axes[i], e) < -0.05;
                const Color color{ 0.95f, 0.96f, 0.98f, away ? 0.45f : 0.95f };
                const double ex = cx + sx * len, ey = cy + sy * len;
                overlay_.line(cx, cy, ex, ey, pass == 0 ? 3.5 : 1.5, pass == 0 ? kHalo : color);
                if (pass == 0) continue;
                // 글자는 선 끝에서 조금 더 나간 자리에 가운데를 맞춘다. 축이 보는 사람 쪽을 향해 선이 짧아져도 겹치지 않는다.
                int tw = 0, th = 0;
                overlay_.measure(names[i], 11, true, tw, th);
                const double n = std::hypot(sx, sy);
                const double dx = n > 1e-6 ? sx / n : 0.0, dy = n > 1e-6 ? sy / n : -1.0;
                overlay_.text(ex + dx * 10.0 - tw * 0.5, ey + dy * 10.0 - th * 0.5, names[i], 11, color, true);
            }
        }
        overlay_.rect(cx - 2.0, cy - 2.0, 4.0, 4.0, Color{ 0.95f, 0.96f, 0.98f, 0.95f });
    }

    // 1-1. 공작물 좌표계의 원점 표시: 원점에서 X, Y, Z 방향으로 뻗는 가는 흰 선과 화살촉, 축 이름.
    //      길이를 화면 픽셀로 정하므로 확대, 축소와 상관없이 같은 크기로 보인다. 형상에 가려지지 않게 위에 겹쳐 그린다.
    //      밝은 형상 위에서도 보이도록 선 아래에 어두운 테두리를 먼저 깐다.
    {
        const double len = 58.0, head = 9.0, headHalf = 3.5;
        const Color kAxis{ 0.95f, 0.96f, 0.98f, 0.95f };
        const Color kHalo{ 0.02f, 0.03f, 0.05f, 0.55f };
        double ox = 0.0, oy = 0.0;
        camera_.project(geom::Vec3(0, 0, 0), w, h, ox, oy);
        const geom::Vec3 r = camera_.right(), u = camera_.up();
        const geom::Vec3 axes[3] = { geom::Vec3(1, 0, 0), geom::Vec3(0, 1, 0), geom::Vec3(0, 0, 1) };
        const wchar_t* names[3] = { L"X", L"Y", L"Z" };
        for (int pass = 0; pass < 2; ++pass) { // 0: 어두운 테두리, 1: 흰 선
            const Color& color = pass == 0 ? kHalo : kAxis;
            const double thick = pass == 0 ? 4.0 : 1.5;
            for (int i = 0; i < 3; ++i) {
                const double sx = geom::dot(axes[i], r), sy = -geom::dot(axes[i], u);
                const double n = std::hypot(sx, sy);
                if (n * len < 8.0) continue; // 보는 사람 쪽을 향하는 축은 점으로만 보이므로 그리지 않는다
                const double dx = sx / n, dy = sy / n; // 화면에서의 방향
                const double ex = ox + sx * len, ey = oy + sy * len;
                overlay_.line(ox, oy, ex, ey, thick, color);
                // 화살촉: 끝에서 뒤로 벌어지는 짧은 선 두 개
                const double bx = ex - dx * head, by = ey - dy * head;
                overlay_.line(ex, ey, bx - dy * headHalf, by + dx * headHalf, thick, color);
                overlay_.line(ex, ey, bx + dy * headHalf, by - dx * headHalf, thick, color);
                if (pass == 1) {
                    int tw = 0, th = 0;
                    overlay_.measure(names[i], 12, true, tw, th);
                    overlay_.text(ex + dx * 12.0 - tw * 0.5, ey + dy * 12.0 - th * 0.5, names[i], 12, kAxis, true);
                }
            }
        }
        // 원점: 속이 빈 작은 네모
        overlay_.rect(ox - 5.0, oy - 5.0, 10.0, 10.0, kHalo);
        overlay_.rect(ox - 3.5, oy - 3.5, 7.0, 7.0, kAxis);
        overlay_.rect(ox - 2.0, oy - 2.0, 4.0, 4.0, Color{ 0.06f, 0.08f, 0.11f, 1.0f });
    }

    // 2. 안내 문구: 다음에 할 일을 알려 준다. 작업 중에는 진행 판이 대신 보인다.
    //    백그라운드 준비 중에는 안내 문구를 그대로 두고, 그 위에 작은 진행 표시를 더한다.
    const bool preparing = quietJob();
    if (job_ && !preparing) {
    } else if (!design_) {
        const std::wstring title = L"설계 형상(STL, STEP, IGES)을 열어 주세요";
        const std::wstring hint = L"파일 > 설계 형상 열기  (Ctrl+O)";
        int tw = 0, th = 0, hw = 0, hh = 0;
        overlay_.measure(title, 22, true, tw, th);
        overlay_.measure(hint, 15, false, hw, hh);
        const double pw = (tw > hw ? tw : hw) + 56.0, ph = th + hh + 46.0;
        panel((w - pw) * 0.5, h * 0.5 - th - 22, pw, ph);
        overlay_.text((w - tw) * 0.5, h * 0.5 - th - 4, title, 22, kText, true);
        overlay_.text((w - hw) * 0.5, h * 0.5 + 6, hint, 15, kTextDim);
    } else if (!result_ || !showResult_) {
        const std::wstring hint = result_ ? L"검증 결과를 숨겼습니다  (툴바의 '검증 결과'로 다시 보기)"
                                  : !programs_.empty() ? L"F5 키로 검증을 실행합니다"
                                                       : L"NC 프로그램을 열어 주세요  (Ctrl+Shift+O)";
        int hw = 0, hh = 0;
        overlay_.measure(hint, 15, false, hw, hh);
        panel(16, h - hh - 32.0, hw + 24.0, hh + 16.0);
        overlay_.text(28, h - hh - 24.0, hint, 15, kText);
    }
    if (preparing) {
        // 저장해 둔 것을 읽는 단계는 진행률을 알 수 없어 백분율을 붙이지 않는다.
        const bool reading = job_->stage.load() == static_cast<int>(cad::LoadStage::ReadFile);
        const double fraction = std::clamp(job_->fraction.load(), 0.0, 1.0);
        std::wstring text = L"검증 준비 중";
        if (!reading) text += L"  " + std::to_wstring(static_cast<int>(fraction * 100.0)) + L"%";
        int tw = 0, th = 0, fw = 0, fh = 0;
        overlay_.measure(L"검증 준비 중  100%", 13, false, fw, fh); // 숫자가 바뀌어도 판의 폭이 변하지 않게
        overlay_.measure(text, 13, false, tw, th);
        const double pw = fw + 24.0, ph = th + 21.0;
        const double px = 16, py = h - 32.0 - ph - 30.0; // 안내 문구 판의 바로 위
        panel(px, py, pw, ph);
        overlay_.text(px + 12, py + 7, text, 13, kTextDim);
        overlay_.rect(px + 12, py + ph - 8, pw - 24, 3, Color{ 1.0f, 1.0f, 1.0f, 0.12f });
        if (!reading && fraction > 0.0) {
            overlay_.rect(px + 12, py + ph - 8, (pw - 24) * fraction, 3, Color{ 0.30f, 0.62f, 1.00f, 1.0f });
        }
    }

    // 2-1. 오른쪽 위의 툴패스 목록: 선 색의 뜻(급속, 가공)과 파일 이름. 숨긴 것은 흐리게 적는다.
    // pathKnown: 고른 위치가 있고 그 자리를 깎은 NC 줄을 안다 (결과를 숨긴 동안에는 표시하지 않는다)
    const bool pathKnown = result_ && showResult_ && selection_ && selectedLine_ != 0
                        && selectedProgram_ < programs_.size();
    if (!programs_.empty()) {
        const std::size_t maxRows = 12;
        const std::size_t rows = (std::min)(programs_.size(), maxRows);
        const bool more = programs_.size() > rows;
        int nameWidth = 0, nameHeight = 0;
        std::vector<std::wstring> names;
        for (std::size_t i = 0; i < rows; ++i) {
            std::wstring name = programs_[i].path.filename().wstring();
            if (name.size() > 28) name = name.substr(0, 25) + L"...";
            int tw = 0, th = 0;
            overlay_.measure(name, 13, pathKnown && i == selectedProgram_, tw, th);
            nameWidth = (std::max)(nameWidth, tw);
            nameHeight = (std::max)(nameHeight, th);
            names.push_back(std::move(name));
        }
        const double rowHeight = 20.0;
        const double pw = (std::max)(nameWidth + 44.0, 168.0);
        const double listTop = 62.0; // 제목과 색 설명 아래에서 파일 이름이 시작하는 높이
        const double ph = listTop + rowHeight * (rows + (more ? 1 : 0)) + 6.0;
        const double x = w - pw - 16.0, y = 16.0;
        panel(x, y, pw, ph);
        overlay_.text(x + 14, y + 10, L"툴패스", 14, kText, true);
        // 색 설명: 모든 프로그램이 같은 색을 쓴다.
        overlay_.rect(x + 14, y + 43, 18, 3, kRapidColor);
        overlay_.text(x + 38, y + 36, L"급속", 13, kTextDim);
        overlay_.rect(x + 86, y + 43, 18, 3, kFeedColor);
        overlay_.text(x + 110, y + 36, L"가공", 13, kTextDim);
        const Color kHidden{ 0.45f, 0.50f, 0.57f, 1.0f };
        for (std::size_t i = 0; i < rows; ++i) {
            const Program& program = programs_[i];
            const double ry = y + listTop + rowHeight * i;
            // 고른 위치를 깎은 프로그램은 NC 코드 패널의 강조와 같은 색으로 표시한다.
            if (pathKnown && i == selectedProgram_) {
                overlay_.rect(x + 6, ry - 1, pw - 12, rowHeight, Color{ kSelected.r, kSelected.g, kSelected.b, 0.16f });
                overlay_.rect(x + 16, ry + 6, 6, 6, kSelected);
                overlay_.text(x + 30, ry, names[i], 13, kSelected, true);
                continue;
            }
            // 보이는 프로그램은 채운 점, 숨긴 프로그램은 흐린 점
            overlay_.rect(x + 16, ry + 6, 6, 6, program.visible ? kText : Color{ 1.0f, 1.0f, 1.0f, 0.18f });
            overlay_.text(x + 30, ry, names[i], 13, program.visible ? kText : kHidden);
        }
        if (more) {
            overlay_.text(x + 30, y + listTop + rowHeight * rows,
                          format(L"외 %zu개", programs_.size() - rows), 13, kTextDim);
        }
    }

    // 결과를 숨겼으면 그에 딸린 레이블과 범례도 그리지 않는다.
    if (!result_ || !showResult_) return;
    const VerifyResult& res = *result_;
    const double maxExcess = res.excess.empty() ? 0.0 : res.excess.front().deviation;
    const double maxGouge = res.gouges.empty() ? 0.0 : -res.gouges.front().deviation;

    // 2-2. 고른 위치를 깎은 NC 줄의 툴패스 구간을 굵은 선으로 강조한다 (그 프로그램의 툴패스를 숨겼더라도 보인다).
    //      형상에 가려지는 부분도 위에 겹쳐 그린다. 어느 길인지 알아보는 것이 목적이기 때문이다.
    if (pathKnown) {
        for (const nc::Segment& seg : selectedPath_) {
            double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
            camera_.project(seg.start, w, h, x0, y0);
            camera_.project(seg.end, w, h, x1, y1);
            overlay_.line(x0, y0, x1, y1, 3.0, kSelected);
        }
    }

    // 3. 과삭 위치마다 NC 줄 번호와 편차를 레이블로 붙인다. 가장 큰 미삭도 하나 표시한다.
    //    selected: 사용자가 고른 위치. 테두리를 둘러 다른 레이블과 구분한다.
    const auto label = [&](const verify::Region& region, const Color& accent, bool selected) {
        double px = 0.0, py = 0.0;
        camera_.project(geom::Vec3(region.x, region.y, shownZ(region.z, region.deviation)), w, h, px, py);
        if (px < 0 || py < 0 || px > w || py > h) return; // 화면 밖

        // 공구가 지나지 않은 곳을 골랐으면 편차 대신 그 사실을 적는다 (그곳의 편차는 소재 여유량일 뿐이다).
        const bool uncut = selected && selection_ && selection_->cls == verify::CellClass::Uncut;
        wchar_t value[64];
        if (uncut) std::swprintf(value, std::size(value), L"툴패스 없음");
        else std::swprintf(value, std::size(value), L"%+.3f mm", region.deviation);
        const std::wstring lineText = lineName(region.line);
        int lw = 0, lh = 0, vw = 0, vh = 0;
        overlay_.measure(lineText, 15, true, lw, lh);
        overlay_.measure(value, 15, false, vw, vh);

        // 판은 위치의 오른쪽 위에 두고 지시선으로 잇는다.
        const double bx = px + 30, by = py - 30 - lh - 10;
        const double bw = 3 + 10 + lw + 10 + vw + 10, bh = lh + 10;
        overlay_.line(px, py, bx, by + bh, 1.5, accent);
        if (selected) {
            overlay_.rect(px - 6.5, py - 6.5, 13, 13, Color{ 0.0f, 0.0f, 0.0f, 0.6f });
            overlay_.rect(px - 5.5, py - 5.5, 11, 11, kSelected);
            overlay_.rect(bx - 3, by - 3, bw + 6, bh + 6, kSelected);
        }
        overlay_.rect(px - 3.5, py - 3.5, 7, 7, Color{ 0.0f, 0.0f, 0.0f, 0.6f });
        overlay_.rect(px - 2.5, py - 2.5, 5, 5, accent);
        panel(bx, by, bw, bh);
        if (selected) overlay_.rect(bx, by, bw, bh, Color{ 0.06f, 0.08f, 0.11f, 1.0f }); // 불투명하게
        overlay_.rect(bx, by, 3, bh, accent);
        overlay_.text(bx + 13, by + 5, lineText, 15, kText, true);
        overlay_.text(bx + 13 + lw + 10, by + 5, value, 15, accent);
    };
    //    고른 위치와 같은 자리의 레이블은 건너뛰고, 고른 위치를 맨 위에 그린다.
    const auto isSelected = [&](const verify::Region& region) {
        return selection_ && selection_->position.x == region.x && selection_->position.y == region.y;
    };
    //    레이블을 꺼 두었으면(보기 툴바의 "NC 줄 레이블") 고른 위치 하나만 그린다.
    for (std::size_t i = 0; showLabels_ && i < res.gouges.size() && i < kMaxGougeLabels; ++i) {
        if (!isSelected(res.gouges[i])) label(res.gouges[i], kGouge, false);
    }
    if (showLabels_ && !res.excess.empty() && !isSelected(res.excess.front())) {
        label(res.excess.front(), kExcess, false);
    }
    if (selection_) {
        verify::Region picked;
        picked.x = selection_->position.x;
        picked.y = selection_->position.y;
        picked.z = selection_->position.z;
        picked.deviation = selection_->deviation;
        picked.line = selection_->line;
        const Color accent = selection_->cls == verify::CellClass::Gouge ? kGouge
                           : selection_->cls == verify::CellClass::Excess ? kExcess
                           : selection_->cls == verify::CellClass::InTolerance ? kInTolerance : kTextDim;
        label(picked, accent, true);
    }

    // 3-1. 왼쪽 아래의 안내: 형상을 눌러 위치를 고를 수 있음을 알린다.
    if (!job_ || quietJob()) {
        const std::wstring hint = L"형상을 클릭하면 그 자리를 깎은 NC 줄을 오른쪽에 보여 줍니다";
        int hw = 0, hh = 0;
        overlay_.measure(hint, 13, false, hw, hh);
        panel(16, h - hh - 30.0, hw + 24.0, hh + 14.0);
        overlay_.text(28, h - hh - 23.0, hint, 13, kTextDim);
    }

    // 4. 왼쪽 위의 범례: 색이 뜻하는 편차 범위와 검증 조건
    {
        const double x = 16, y = 16, pw = 236, ph = 278;
        panel(x, y, pw, ph);
        overlay_.text(x + 14, y + 12, L"편차 (mm)", 16, kText, true);

        // 색 막대: 위에서부터 미삭(진함→옅음), 공차 이내, 과삭(옅음→진함)
        const double bx = x + 14, by = y + 46, bw = 14, seg = 58, mid = 26;
        float c0[4], c1[4];
        const auto toColor = [](const float c[4]) { return Color{ c[0], c[1], c[2], 1.0f }; };
        deviationColor(1.0, verify::CellClass::Excess, 1.0, 1.0, c0);
        deviationColor(0.0, verify::CellClass::Excess, 1.0, 1.0, c1);
        overlay_.gradientRect(bx, by, bw, seg, toColor(c0), toColor(c1));
        deviationColor(0.0, verify::CellClass::InTolerance, 1.0, 1.0, c0);
        overlay_.rect(bx, by + seg, bw, mid, toColor(c0));
        deviationColor(0.0, verify::CellClass::Gouge, 1.0, 1.0, c0);
        deviationColor(-1.0, verify::CellClass::Gouge, 1.0, 1.0, c1);
        overlay_.gradientRect(bx, by + seg + mid, bw, seg, toColor(c0), toColor(c1));

        wchar_t buf[64];
        const double tx = bx + bw + 12;
        std::swprintf(buf, std::size(buf), L"%+.3f", maxExcess);
        overlay_.text(tx, by - 2, res.excess.empty() ? L"없음" : buf, 15, kText, true);
        overlay_.text(tx + 82, by - 2, L"미삭 최대", 15, kTextDim);
        std::swprintf(buf, std::size(buf), L"±%.3f", settings_.tolerance);
        overlay_.text(tx, by + seg + 4, buf, 15, kText, true);
        overlay_.text(tx + 82, by + seg + 4, L"공차 이내", 15, kTextDim);
        std::swprintf(buf, std::size(buf), L"%+.3f", -maxGouge);
        overlay_.text(tx, by + seg + mid + seg - 17, res.gouges.empty() ? L"없음" : buf, 15, kText, true);
        overlay_.text(tx + 82, by + seg + mid + seg - 17, L"과삭 최대", 15, kTextDim);

        std::swprintf(buf, std::size(buf), L"볼 엔드밀 D%g  ·  격자 %g mm", settings_.toolDiameter,
                      settings_.cell);
        overlay_.text(x + 14, by + seg + mid + seg + 14, buf, 13, kTextDim);

        // 화면에 그리는 정점 간격. 축소해 볼 때는 격자를 건너뛰어 그리므로 계산 격자보다 넓다.
        // (색은 건너뛴 칸 중 가장 나쁜 것을 따르므로 과삭이 빠지지는 않는다. 확대하면 격자 간격까지 좁아진다.)
        // 회색: 공구가 지나지 않은 곳. 미삭으로 보지 않는다.
        overlay_.rect(x + 14, by + seg + mid + seg + 59, 10, 10, Color{ 0.62f, 0.64f, 0.67f, 1.0f });
        overlay_.text(x + 32, by + seg + mid + seg + 55, L"회색: 툴패스가 지나지 않은 곳", 13, kTextDim);
        if (drawingOnDesign()) {
            overlay_.text(x + 14, by + seg + mid + seg + 34, L"설계 형상에 표시 (위에서 투영)", 13, kTextDim);
        } else if (resultView_) {
            std::swprintf(buf, std::size(buf), L"화면 표시 간격 %g mm", resultView_->shownSpacing());
            overlay_.text(x + 14, by + seg + mid + seg + 34, buf, 13, kTextDim);
        }
    }
}

// 진행 판의 크기와, 두 개를 함께 보일 때의 간격 (픽셀)
constexpr double kProgressPanelWidth = 460, kProgressPanelHeight = 122, kProgressPanelGap = 12;

// 작업(읽기, 검증) 중에 화면 가운데에 보이는 판: 제목, 파일 이름, 단계, 진행 막대와 백분율, 경과 시간과 남은 시간
void ViewerApp::buildProgressPanel(Job& load, int w, double top) {
    const Color kPanel{ 0.06f, 0.08f, 0.11f, 0.92f };
    const Color kPanelEdge{ 1.0f, 1.0f, 1.0f, 0.14f };
    const Color kText{ 0.93f, 0.95f, 0.97f, 1.0f };
    const Color kTextDim{ 0.62f, 0.68f, 0.76f, 1.0f };
    const Color kTrack{ 1.0f, 1.0f, 1.0f, 0.12f };
    const Color kFill{ 0.30f, 0.62f, 1.00f, 1.0f };

    // 작업 스레드가 적어 둔 값을 읽는다.
    const int stageValue = load.stage.load();
    const bool programs = load.kind == JobKind::OpenPrograms;
    const bool verifyJob = load.kind == JobKind::Prepare || load.kind == JobKind::Verify; // 준비도 F5를 누른 뒤에는 검증의 일부다
    const double fraction = std::clamp(load.fraction.load(), 0.0, 1.0);
    const bool canceling = load.cancel.load();
    // 중간 진행률을 알려 주지 않는 단계(STEP, IGES 원본 파일의 해석)만 백분율 대신 움직이는 막대를 보여 준다.
    const bool unknown = !load.known.load();
    const double elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - load.started).count();

    const wchar_t* stageText = L"";
    switch (stageValue) {
    case static_cast<int>(cad::LoadStage::ReadFile):
        stageText = verifyJob ? L"저장해 둔 설계 높이를 읽는 중" : L"파일을 읽는 중";
        break;
    case static_cast<int>(cad::LoadStage::Convert):    stageText = L"곡면 형상으로 바꾸는 중"; break;
    case static_cast<int>(cad::LoadStage::Sew):        stageText = L"면 사이의 틈을 봉합하는 중"; break;
    case static_cast<int>(cad::LoadStage::Tessellate):
        stageText = verifyJob ? L"설계 곡면을 정밀하게 나누는 중 (처음 한 번)" : L"곡면을 삼각형으로 나누는 중";
        break;
    case static_cast<int>(cad::LoadStage::Collect):    stageText = L"삼각형을 모으는 중"; break;
    case static_cast<int>(cad::LoadStage::Heights):    stageText = L"설계 높이를 계산하는 중"; break;
    case kStagePrepareDisplay: stageText = L"화면에 그릴 준비를 하는 중"; break;
    case kStageVerify:         stageText = L"가공 결과를 계산하는 중"; break;
    case kStageNcRead:         stageText = L"파일을 읽는 중"; break;
    case kStageNcParse:        stageText = L"NC 코드를 해석하는 중"; break;
    case kStageNcToolpath:     stageText = L"툴패스를 만드는 중"; break;
    }
    if (canceling) stageText = L"취소하는 중";

    // 파일 이름. NC 프로그램을 여러 개 여는 중이면 몇째 파일인지 붙인다.
    std::wstring name = load.label;
    std::wstring order;
    if (programs && !load.paths.empty()) {
        const std::size_t index =
            (std::min)(static_cast<std::size_t>(load.fileIndex.load()), load.paths.size() - 1);
        name = load.paths[index].filename().wstring();
        if (load.paths.size() > 1) order = format(L" (%zu/%zu)", index + 1, load.paths.size());
    }
    if (name.size() > 34) name = name.substr(0, 31) + L"...";
    name += order;

    const double pw = kProgressPanelWidth, ph = kProgressPanelHeight;
    const double x = std::floor((w - pw) * 0.5), y = top;
    overlay_.rect(x - 1, y - 1, pw + 2, ph + 2, kPanelEdge);
    overlay_.rect(x, y, pw, ph, kPanel);

    // 첫 줄: 제목과 파일 이름
    const std::wstring title =
        programs ? L"NC 프로그램을 여는 중" : verifyJob ? L"검증하는 중" : L"설계 형상을 여는 중";
    int tw = 0, th = 0;
    overlay_.measure(title, 17, true, tw, th);
    overlay_.text(x + 20, y + 16, title, 17, kText, true);
    overlay_.text(x + 20 + tw + 12, y + 19, name, 14, kTextDim);

    // 둘째 줄: 단계와 백분율
    overlay_.text(x + 20, y + 48, stageText, 14, kText);
    if (!unknown) {
        const std::wstring percent = std::to_wstring(static_cast<int>(fraction * 100.0)) + L"%";
        int vw = 0, vh = 0;
        overlay_.measure(percent, 14, true, vw, vh);
        overlay_.text(x + pw - 20 - vw, y + 48, percent, 14, kText, true);
    }

    // 진행 막대
    const double bx = x + 20, by = y + 76, bw = pw - 40, bh = 8;
    overlay_.rect(bx, by, bw, bh, kTrack);
    if (unknown) {
        const double seg = bw * 0.25;
        const double pos = std::fmod(elapsed * 0.7, 1.0) * (bw + seg) - seg; // 왼쪽 밖에서 오른쪽 밖으로
        const double x0 = (std::max)(pos, 0.0), x1 = (std::min)(pos + seg, bw);
        if (x1 > x0) overlay_.rect(bx + x0, by, x1 - x0, bh, kFill);
    } else if (fraction > 0.0) {
        overlay_.rect(bx, by, bw * fraction, bh, kFill);
    }

    // 셋째 줄: 경과 시간, 남은 시간(어림), 취소 방법
    // 남은 시간은 남은 일 전체가 지금 단계의 빠르기로 간다고 보고 셈한다. 단계가 바뀌면 다시 잰다.
    const auto now = std::chrono::steady_clock::now();
    ProgressClock& clock = load.clock;
    if (stageValue != clock.stage) {
        clock.stage = stageValue;
        clock.start = now;
        clock.startFraction = fraction;
    }
    std::wstring timeText = std::to_wstring(static_cast<int>(elapsed)) + L"초 경과";
    const double stageElapsed = std::chrono::duration<double>(now - clock.start).count();
    const double gained = fraction - clock.startFraction; // 이 단계에서 오른 진행률
    // 처음 1초와, 이 단계에서 2%도 오르지 않았을 때는 어림이 크게 흔들려 적지 않는다.
    if (!unknown && !canceling && stageElapsed >= 1.0 && gained >= 0.02 && fraction < 1.0) {
        const double remaining = stageElapsed * (1.0 - fraction) / gained;
        const int seconds = static_cast<int>(std::ceil(remaining));
        timeText += seconds >= 60 ? format(L"  ·  약 %d분 %d초 남음", seconds / 60, seconds % 60)
                                  : format(L"  ·  약 %d초 남음", seconds);
    }
    overlay_.text(x + 20, y + 94, timeText, 13, kTextDim);
    const std::wstring hint = L"Esc 키로 취소";
    int hw = 0, hh = 0;
    overlay_.measure(hint, 13, false, hw, hh);
    overlay_.text(x + pw - 20 - hw, y + 94, hint, 13, kTextDim);
}

bool ViewerApp::drawFrame(int w, int h) {
    buildOverlay(w, h);
    // 사용자가 기다리는 작업이면 진행 판을 띄운다. 다른 요소 위에 보이도록 마지막에 넣는다.
    // 설계 형상(또는 검증)과 NC 프로그램을 함께 읽는 중이면 판 두 개를 위아래로 놓는다.
    {
        Job* shown[2] = {};
        int count = 0;
        if (job_ && !quietJob()) shown[count++] = job_.get();
        if (programJob_) shown[count++] = programJob_.get();
        double top = std::floor((h - (count * kProgressPanelHeight + (count - 1) * kProgressPanelGap)) * 0.5);
        for (int i = 0; i < count; ++i) {
            buildProgressPanel(*shown[i], w, top);
            top += kProgressPanelHeight + kProgressPanelGap;
        }
    }

    FrameScene scene;
    camera_.viewProjection(scene.mvp, w, h);
    // 선은 화면 1.5픽셀에 해당하는 길이만큼 보는 사람 쪽으로 당겨, 면 위의 툴패스가 묻히지 않게 한다.
    camera_.viewProjection(scene.lineMvp, w, h,
                           h > 0 ? kLineLiftPixels * camera_.viewHeight / h : 0.0);
    // 빛은 보는 방향에서 약간 위쪽, 오른쪽에서 온다.
    const geom::Vec3 light = camera_.toEye() + camera_.up() * 0.35 + camera_.right() * 0.25;
    scene.light[0] = static_cast<float>(light.x);
    scene.light[1] = static_cast<float>(light.y);
    scene.light[2] = static_cast<float>(light.z);
    scene.center[0] = static_cast<float>(camera_.target.x);
    scene.center[1] = static_cast<float>(camera_.target.y);
    scene.center[2] = static_cast<float>(camera_.target.z);
    // 검증 결과가 보이는 중이면 그것만, 아니면 설계 형상을 그린다 (각각 보기 툴바에서 숨길 수 있다).
    // 결과 형상은 확대율에 맞는 단계의 타일을 골라 그린다 (필요한 타일을 이때 만들어 올린다).
    // 결과를 설계 형상에 표시하는 중이면 가공 후 형상 대신 설계 형상에 편차 색 지도를 입혀 그린다.
    if (drawingOnDesign()) {
        scene.meshes.push_back(designMeshId_);
        scene.colorMapMesh = designMeshId_;
    } else if (resultView_ && showResult_) resultView_->select(camera_, w, h, scene.meshes);
    else if (designMeshId_ >= 0 && showDesign_) scene.meshes.push_back(designMeshId_);
    // 툴패스: 보이게 해 둔 프로그램만
    for (const Program& program : programs_) {
        if (program.visible && program.meshId >= 0) scene.meshes.push_back(program.meshId);
    }
    scene.overlay = &overlay_.vertices();
    scene.backgroundCount = overlay_.backgroundCount();
    // 새 글자가 추가되었으면 텍스처를 다시 올린다.
    if (atlas_.consumeDirty()) scene.atlasPixels = atlas_.pixels();
    return renderer_.drawFrame(scene);
}

} // namespace dure::viewer