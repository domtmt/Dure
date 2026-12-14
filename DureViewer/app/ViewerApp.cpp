#include "app/ViewerApp.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <exception>
#include <stdexcept>

#include "app/SceneMesh.h"
#include "io/StlReader.h"
#include "platform/FileDialog.h"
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

} // namespace

ViewerApp::ViewerApp(MainFrame& frame, Renderer& renderer)
    : frame_(frame), renderer_(renderer), atlas_(Renderer::kTextAtlasSize), overlay_(atlas_) {
    rebuildScene();
    updateUi();
}

void ViewerApp::handleCommand(int id) {
    try {
        switch (id) {
        case kCmdOpenDesign:
            if (const auto path = showOpenFileDialog(
                    frame_.hwnd(), L"설계 형상 열기",
                    L"STL 파일 (*.stl)\0*.stl\0모든 파일 (*.*)\0*.*\0")) {
                openDesign(*path);
            }
            break;
        case kCmdOpenProgram:
            if (const auto path = showOpenFileDialog(
                    frame_.hwnd(), L"NC 프로그램 열기",
                    L"NC 파일 (*.nc;*.tap;*.cnc;*.txt)\0*.nc;*.tap;*.cnc;*.txt\0모든 파일 (*.*)\0*.*\0")) {
                openProgram(*path);
            }
            break;
        case kCmdRunVerification:
            if (!mesh_ || !program_) break; // 단축키로 들어온 경우
            runVerification();
            showResultDialog();
            break;
        case kCmdAbout:
            showAbout();
            break;
        case kCmdFitAll:
            if (mesh_) camera_.fit(mesh_->bounds());
            break;
        case kCmdViewIso:
            camera_.setIso();
            if (mesh_) camera_.fit(mesh_->bounds());
            break;
        case kCmdViewTop:
            camera_.setTop();
            if (mesh_) camera_.fit(mesh_->bounds());
            break;
        default:
            break;
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        MessageBoxW(frame_.hwnd(), widen(e.what()).c_str(), L"Dure Viewer", MB_OK | MB_ICONERROR);
    }
}

void ViewerApp::openDesign(const std::filesystem::path& path) {
    geom::Mesh mesh = io::readStl(path); // 실패하면 기존 상태를 그대로 둔다
    mesh_ = std::move(mesh);
    designPath_ = path;
    result_.reset(); // 입력이 바뀌었으므로 이전 결과는 버린다
    std::printf("design: %s (%zu triangles)\n", path.string().c_str(), mesh_->triangles.size());
    camera_.fit(mesh_->bounds());
    rebuildScene();
    updateUi();
}

void ViewerApp::openProgram(const std::filesystem::path& path) {
    nc::NcParseResult parsed = nc::parseNcFile(path);
    program_ = std::move(parsed);
    programPath_ = path;
    result_.reset();
    std::printf("program: %s (%zu segments, %zu warnings)\n", path.string().c_str(),
                program_->program.segments.size(), program_->warnings.size());
    rebuildScene();
    updateUi();
}

void ViewerApp::runVerification() {
    if (!mesh_ || !program_) {
        throw std::runtime_error("open a design (STL) and an NC program first");
    }

    nc::Tool tool;
    tool.type = nc::ToolType::Ball;
    tool.diameter = settings_.toolDiameter;
    tool.cornerRadius = tool.radius();

    // 소재 → 절삭 → 설계와 비교 → 영역 묶기 (CutDiffCli와 같은 순서)
    zmap::ZMap cut = zmap::makeStock(mesh_->bounds(), settings_.cell, settings_.stock);
    const zmap::ZMap design = zmap::makeDesignMap(*mesh_, cut);
    zmap::simulate(cut, program_->program, tool);

    VerifyResult r;
    r.deviation = verify::computeDeviation(cut, design, settings_.tolerance);
    r.gouges = verify::findRegions(r.deviation, cut, verify::CellClass::Gouge);
    r.excess = verify::findRegions(r.deviation, cut, verify::CellClass::Excess);

    std::printf("verification: grid %d x %d, gouge regions %zu, excess regions %zu\n",
                cut.nx, cut.ny, r.gouges.size(), r.excess.size());
    for (const verify::Region& g : r.gouges) {
        std::printf("  gouge %+.3f mm at X%.3f Y%.3f Z%.3f, NC line %u\n",
                    g.deviation, g.x, g.y, g.z, g.line);
    }
    if (!r.excess.empty()) {
        std::printf("  max excess %+.3f mm at X%.3f Y%.3f\n",
                    r.excess.front().deviation, r.excess.front().x, r.excess.front().y);
    }

    r.cut = std::move(cut);
    result_ = std::move(r);
    rebuildScene();
    updateUi();
}

void ViewerApp::updateUi() {
    // 제목: 열린 파일 이름
    std::wstring title = L"Dure Viewer";
    if (!designPath_.empty()) title += L" - " + designPath_.filename().wstring();
    if (!programPath_.empty()) title += L" + " + programPath_.filename().wstring();
    frame_.setTitle(title);

    // 상태 표시줄 1: 설계 형상
    if (mesh_) {
        const geom::Vec3 size = mesh_->bounds().size();
        frame_.setStatus(kStatusDesign, format(L"설계: 삼각형 %zu개, %.1f x %.1f x %.1f mm",
                                               mesh_->triangles.size(), size.x, size.y, size.z));
    } else {
        frame_.setStatus(kStatusDesign, L"설계: 없음 (Ctrl+O)");
    }

    // 상태 표시줄 2: NC 프로그램
    if (program_) {
        const nc::NcProgram& p = program_->program;
        frame_.setStatus(kStatusProgram, format(L"NC: 구간 %zu개, 절삭 %.1f mm, 경고 %zu건",
                                                p.segments.size(), p.cutLength(),
                                                program_->warnings.size()));
    } else {
        frame_.setStatus(kStatusProgram, L"NC: 없음 (Ctrl+Shift+O)");
    }

    // 상태 표시줄 3: 검증 결과
    if (result_) {
        std::wstring text = format(L"과삭 %zu곳", result_->gouges.size());
        if (!result_->gouges.empty()) {
            const verify::Region& g = result_->gouges.front();
            text += format(L" (최대 %+.3f mm, X%.3f Y%.3f, NC %u줄)", g.deviation, g.x, g.y, g.line);
        }
        if (!result_->excess.empty()) {
            text += format(L" / 미삭 최대 %+.3f mm", result_->excess.front().deviation);
        }
        frame_.setStatus(kStatusResult, text);
    } else if (mesh_ && program_) {
        frame_.setStatus(kStatusResult, L"검증 준비됨 (F5)");
    } else {
        frame_.setStatus(kStatusResult, L"");
    }

    frame_.enableCommand(kCmdRunVerification, mesh_.has_value() && program_.has_value());
}

void ViewerApp::showResultDialog() {
    if (!result_) return;
    const VerifyResult& r = *result_;

    std::wstring text = format(
        L"공구: 볼 엔드밀 지름 %.3f mm\n격자 간격 %.3f mm, 공차 %.3f mm, 소재 여유량 %.3f mm\n\n",
        settings_.toolDiameter, settings_.cell, settings_.tolerance, settings_.stock);

    text += format(L"과삭 영역: %zu곳\n", r.gouges.size());
    const std::size_t shown = (std::min)(r.gouges.size(), static_cast<std::size_t>(10));
    for (std::size_t i = 0; i < shown; ++i) {
        const verify::Region& g = r.gouges[i];
        text += format(L"  %zu. %+.3f mm, X%.3f Y%.3f Z%.3f, NC %u줄\n",
                       i + 1, g.deviation, g.x, g.y, g.z, g.line);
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

void ViewerApp::rebuildScene() {
    renderer_.destroyMesh(designMeshId_);
    renderer_.destroyMesh(resultMeshId_);
    renderer_.destroyMesh(axesMeshId_);
    designMeshId_ = resultMeshId_ = axesMeshId_ = -1;

    // 축 길이는 형상 크기에 맞춘다. 형상이 없으면 100 mm.
    double axisLength = 100.0;
    if (mesh_) {
        const geom::Aabb b = mesh_->bounds();
        axisLength = 1.25 * (std::max)({ std::fabs(b.min.x), std::fabs(b.max.x),
                                         std::fabs(b.min.y), std::fabs(b.max.y),
                                         std::fabs(b.min.z), std::fabs(b.max.z), 1e-3 });
    }
    const MeshData axes = buildAxes(axisLength);
    axesMeshId_ = renderer_.createMesh(axes.vertices, axes.indices, true);

    if (result_) {
        // 검증 결과가 있으면 편차 색을 입힌 가공 후 형상만 보여 준다.
        // (설계 형상을 함께 그리면 과삭 부위가 설계 면 아래에 가려진다.)
        const MeshData m = buildDeviationMesh(result_->cut, result_->deviation,
                                              mesh_ ? mesh_->bounds().min.z : 0.0);
        if (!m.vertices.empty()) resultMeshId_ = renderer_.createMesh(m.vertices, m.indices, false);
    } else if (mesh_) {
        const MeshData m = buildDesignMesh(*mesh_);
        designMeshId_ = renderer_.createMesh(m.vertices, m.indices, false);
    }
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
    const Color kAxisX{ 0.96f, 0.36f, 0.36f, 1.0f };
    const Color kAxisY{ 0.38f, 0.86f, 0.42f, 1.0f };
    const Color kAxisZ{ 0.42f, 0.62f, 1.00f, 1.0f };
    const Color kGouge{ 1.00f, 0.45f, 0.35f, 1.0f };
    const Color kExcess{ 0.45f, 0.70f, 1.00f, 1.0f };

    // 테두리가 있는 반투명 판
    const auto panel = [&](double x, double y, double pw, double ph) {
        overlay_.rect(x - 1, y - 1, pw + 2, ph + 2, kPanelEdge);
        overlay_.rect(x, y, pw, ph, kPanel);
    };

    overlay_.begin(w, h);

    // 0. 배경: 위에서 아래로 어두워지는 그라데이션 (3차원 형상 뒤에 그려진다)
    overlay_.gradientRect(0, 0, w, h, kBgTop, kBgBottom);
    overlay_.endBackground();

    // 1. 오른쪽 아래의 축 표시: 현재 보는 방향에서 X, Y, Z가 어디를 향하는지 보여 준다.
    {
        const double cx = w - 76.0, cy = h - 76.0, len = 44.0;
        const geom::Vec3 r = camera_.right(), u = camera_.up();
        const geom::Vec3 axes[3] = { geom::Vec3(1, 0, 0), geom::Vec3(0, 1, 0), geom::Vec3(0, 0, 1) };
        const Color colors[3] = { kAxisX, kAxisY, kAxisZ };
        const wchar_t* names[3] = { L"X", L"Y", L"Z" };
        for (int i = 0; i < 3; ++i) {
            const double sx = geom::dot(axes[i], r), sy = -geom::dot(axes[i], u);
            overlay_.line(cx, cy, cx + sx * len, cy + sy * len, 2.0, colors[i]);
            overlay_.text(cx + sx * (len + 12) - 5, cy + sy * (len + 12) - 9, names[i], 15, colors[i], true);
        }
    }

    // 2. 안내 문구: 다음에 할 일을 알려 준다.
    if (!mesh_) {
        const std::wstring title = L"설계 형상(STL)을 열어 주세요";
        const std::wstring hint = L"파일 > 설계 형상 열기  (Ctrl+O)";
        int tw = 0, th = 0, hw = 0, hh = 0;
        overlay_.measure(title, 22, true, tw, th);
        overlay_.measure(hint, 15, false, hw, hh);
        const double pw = (tw > hw ? tw : hw) + 56.0, ph = th + hh + 46.0;
        panel((w - pw) * 0.5, h * 0.5 - th - 22, pw, ph);
        overlay_.text((w - tw) * 0.5, h * 0.5 - th - 4, title, 22, kText, true);
        overlay_.text((w - hw) * 0.5, h * 0.5 + 6, hint, 15, kTextDim);
    } else if (!result_) {
        const std::wstring hint = program_ ? L"F5 키로 검증을 실행합니다"
                                           : L"NC 프로그램을 열어 주세요  (Ctrl+Shift+O)";
        int hw = 0, hh = 0;
        overlay_.measure(hint, 15, false, hw, hh);
        panel(16, h - hh - 32.0, hw + 24.0, hh + 16.0);
        overlay_.text(28, h - hh - 24.0, hint, 15, kText);
    }

    if (!result_) return;
    const VerifyResult& res = *result_;
    const double maxExcess = res.excess.empty() ? 0.0 : res.excess.front().deviation;
    const double maxGouge = res.gouges.empty() ? 0.0 : -res.gouges.front().deviation;

    // 3. 과삭 위치마다 NC 줄 번호와 편차를 레이블로 붙인다. 가장 큰 미삭도 하나 표시한다.
    const auto label = [&](const verify::Region& region, const Color& accent) {
        double px = 0.0, py = 0.0;
        camera_.project(geom::Vec3(region.x, region.y, region.z), w, h, px, py);
        if (px < 0 || py < 0 || px > w || py > h) return; // 화면 밖

        wchar_t value[64];
        std::swprintf(value, std::size(value), L"%+.3f mm", region.deviation);
        const std::wstring lineText = region.line != 0 ? L"N" + std::to_wstring(region.line)
                                                       : std::wstring(L"미절삭");
        int lw = 0, lh = 0, vw = 0, vh = 0;
        overlay_.measure(lineText, 15, true, lw, lh);
        overlay_.measure(value, 15, false, vw, vh);

        // 판은 위치의 오른쪽 위에 두고 지시선으로 잇는다.
        const double bx = px + 30, by = py - 30 - lh - 10;
        const double bw = 3 + 10 + lw + 10 + vw + 10, bh = lh + 10;
        overlay_.line(px, py, bx, by + bh, 1.5, accent);
        overlay_.rect(px - 3.5, py - 3.5, 7, 7, Color{ 0.0f, 0.0f, 0.0f, 0.6f });
        overlay_.rect(px - 2.5, py - 2.5, 5, 5, accent);
        panel(bx, by, bw, bh);
        overlay_.rect(bx, by, 3, bh, accent);
        overlay_.text(bx + 13, by + 5, lineText, 15, kText, true);
        overlay_.text(bx + 13 + lw + 10, by + 5, value, 15, accent);
    };
    const std::size_t maxLabels = 20;
    for (std::size_t i = 0; i < res.gouges.size() && i < maxLabels; ++i) label(res.gouges[i], kGouge);
    if (!res.excess.empty()) label(res.excess.front(), kExcess);

    // 4. 왼쪽 위의 범례: 색이 뜻하는 편차 범위와 검증 조건
    {
        const double x = 16, y = 16, pw = 236, ph = 236;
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
        overlay_.text(tx + 70, by - 2, L"미삭 최대", 15, kTextDim);
        std::swprintf(buf, std::size(buf), L"±%.3f", settings_.tolerance);
        overlay_.text(tx, by + seg + 4, buf, 15, kText, true);
        overlay_.text(tx + 70, by + seg + 4, L"공차 이내", 15, kTextDim);
        std::swprintf(buf, std::size(buf), L"%+.3f", -maxGouge);
        overlay_.text(tx, by + seg + mid + seg - 17, res.gouges.empty() ? L"없음" : buf, 15, kText, true);
        overlay_.text(tx + 70, by + seg + mid + seg - 17, L"과삭 최대", 15, kTextDim);

        std::swprintf(buf, std::size(buf), L"볼 엔드밀 D%g  ·  격자 %g mm", settings_.toolDiameter,
                      settings_.cell);
        overlay_.text(x + 14, by + seg + mid + seg + 14, buf, 13, kTextDim);
    }
}

bool ViewerApp::drawFrame(int w, int h) {
    buildOverlay(w, h);

    FrameScene scene;
    camera_.viewProjection(scene.mvp, w, h);
    // 빛은 보는 방향에서 약간 위쪽, 오른쪽에서 온다.
    const geom::Vec3 light = camera_.toEye() + camera_.up() * 0.35 + camera_.right() * 0.25;
    scene.light[0] = static_cast<float>(light.x);
    scene.light[1] = static_cast<float>(light.y);
    scene.light[2] = static_cast<float>(light.z);
    if (designMeshId_ >= 0) scene.meshes.push_back(designMeshId_);
    if (resultMeshId_ >= 0) scene.meshes.push_back(resultMeshId_);
    if (axesMeshId_ >= 0) scene.meshes.push_back(axesMeshId_);
    scene.overlay = &overlay_.vertices();
    scene.backgroundCount = overlay_.backgroundCount();
    // 새 글자가 추가되었으면 텍스처를 다시 올린다.
    if (atlas_.consumeDirty()) scene.atlasPixels = atlas_.pixels();
    return renderer_.drawFrame(scene);
}

} // namespace dure::viewer