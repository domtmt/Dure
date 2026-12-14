// DureEngine 테스트. 외부 프레임워크 없이 CHECK 매크로와 실패 횟수로 구성한다.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>

#include "geom/Aabb.h"
#include "geom/Mesh.h"
#include "geom/Vec3.h"
#include "io/StlReader.h"
#include "nc/NcParser.h"
#include "nc/Tool.h"
#include "verify/Deviation.h"
#include "zmap/BallCut.h"
#include "zmap/ZMap.h"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                        \
    } while (0)

bool near(double a, double b, double eps = 1e-9) {
    return std::fabs(a - b) <= eps;
}

// samples 폴더를 현재 작업 디렉터리에서 위로 올라가며 찾는다.
std::filesystem::path findSamples() {
    namespace fs = std::filesystem;
    fs::path dir = fs::current_path();
    for (;;) {
        const fs::path candidate = dir / "samples";
        if (fs::exists(candidate / "cube.stl")) return candidate;
        const fs::path parent = dir.parent_path();
        if (parent.empty() || parent == dir) break;
        dir = parent;
    }
    throw std::runtime_error("samples folder not found");
}

using dure::geom::Aabb;
using dure::geom::Vec3;
using dure::nc::MoveType;

void testVec3() {
    const Vec3 a(1, 2, 3), b(4, 5, 6);
    CHECK(a + b == Vec3(5, 7, 9));
    CHECK(b - a == Vec3(3, 3, 3));
    CHECK(a * 2.0 == Vec3(2, 4, 6));
    CHECK(a != b);
    CHECK(near(dot(a, b), 32.0));
    CHECK(cross(Vec3(1, 0, 0), Vec3(0, 1, 0)) == Vec3(0, 0, 1));
    CHECK(near(length(Vec3(3, 4, 0)), 5.0));
}

void testAabb() {
    Aabb box;
    CHECK(!box.valid());
    CHECK(box.size() == Vec3(0, 0, 0));

    box.expand(Vec3(1, 2, 3));
    CHECK(box.valid());
    box.expand(Vec3(-1, 5, 0));
    CHECK(box.min == Vec3(-1, 2, 0));
    CHECK(box.max == Vec3(1, 5, 3));
    CHECK(box.size() == Vec3(2, 3, 3));

    Aabb other;
    other.expand(Vec3(0, 0, 0));
    other.expand(Vec3(10, 10, 10));
    CHECK(box.overlaps(other));

    Aabb far;
    far.expand(Vec3(20, 20, 20));
    far.expand(Vec3(30, 30, 30));
    CHECK(!box.overlaps(far));
    CHECK(!box.overlaps(Aabb())); // 비어 있는 상자와는 겹치지 않음

    box.expand(far);
    CHECK(box.max == Vec3(30, 30, 30));
    box.expand(Aabb()); // 비어 있는 상자는 무시
    CHECK(box.min == Vec3(-1, 2, 0));
}

void testStl(const std::filesystem::path& samples) {
    const dure::geom::Mesh mesh = dure::io::readStl(samples / "cube.stl");
    CHECK(mesh.triangles.size() == 12);
    const Aabb b = mesh.bounds();
    CHECK(b.min == Vec3(0, 0, 0));
    CHECK(b.max == Vec3(10, 10, 10));

    bool threw = false;
    try {
        dure::io::readStl(samples / "no_such_file.stl");
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

void testNcParser() {
    // 모달 G01, 주석 제거, 줄 번호, 공구 번호와 이송
    {
        std::istringstream in(
            "%\n"                              // 1
            "O0001 (TEST X99.)\n"              // 2
            "N10 T3 M06\n"                     // 3
            "N20 G90 G00 X0. Y0. Z10.\n"       // 4: 시작 위치만 확정
            "N30 G01 Z0. F200 ; plunge X50.\n" // 5
            "N40 X10. (MODAL G01) \n"          // 6
            "\n"                               // 7
            "N50 Y5. F500\n"                   // 8
            "N60 Y5.\n"                        // 9: 이동량 0
            "N70 G00 Z10.\n"                   // 10
            "%\n");
        const dure::nc::NcParseResult r = dure::nc::parseNc(in);
        const auto& s = r.program.segments;
        CHECK(r.warnings.empty());
        CHECK(s.size() == 4);
        if (s.size() == 4) {
            CHECK(s[0].type == MoveType::Linear);
            CHECK(s[0].start == Vec3(0, 0, 10));
            CHECK(s[0].end == Vec3(0, 0, 0));
            CHECK(s[0].line == 5);
            CHECK(s[0].tool == 3);
            CHECK(near(s[0].feed, 200.0));

            CHECK(s[1].type == MoveType::Linear); // 모달 G01
            CHECK(s[1].end == Vec3(10, 0, 0));
            CHECK(s[1].line == 6);
            CHECK(near(s[1].feed, 200.0));

            CHECK(s[2].end == Vec3(10, 5, 0));
            CHECK(s[2].line == 8);
            CHECK(near(s[2].feed, 500.0));

            CHECK(s[3].type == MoveType::Rapid);
            CHECK(s[3].line == 10);
            CHECK(s[3].tool == 3);
        }
        CHECK(r.program.count(MoveType::Rapid) == 1);
        CHECK(r.program.count(MoveType::Linear) == 3);
        CHECK(near(r.program.cutLength(), 25.0));
        const Aabb cb = r.program.cutBounds();
        CHECK(cb.min == Vec3(0, 0, 0));
        CHECK(cb.max == Vec3(10, 5, 10));
    }

    // G91 증분, 첫 좌표 지령에서 지정되지 않은 축은 0
    {
        std::istringstream in(
            "G90 G00 X5.\n"     // 1: 시작 (5, 0, 0)
            "G91 G01 X1. Y2.\n" // 2
            "Z-3.\n"            // 3
            "G90 X0\n");        // 4
        const dure::nc::NcParseResult r = dure::nc::parseNc(in);
        const auto& s = r.program.segments;
        CHECK(s.size() == 3);
        if (s.size() == 3) {
            CHECK(s[0].start == Vec3(5, 0, 0));
            CHECK(s[0].end == Vec3(6, 2, 0));
            CHECK(s[1].end == Vec3(6, 2, -3));
            CHECK(s[2].end == Vec3(0, 2, -3));
            CHECK(s[2].line == 4);
        }
    }

    // 원호는 직선으로 대체하고 경고는 한 번만
    {
        std::istringstream in(
            "G00 X0 Y0 Z0\n"
            "G02 X10. Y0. I5. J0. F100\n"
            "G03 X0. Y0. I-5. J0.\n"
            "G01 X1.\n");
        const dure::nc::NcParseResult r = dure::nc::parseNc(in);
        CHECK(r.warnings.size() == 1);
        CHECK(r.program.segments.size() == 3);
        CHECK(r.program.count(MoveType::Linear) == 3);
        if (r.program.segments.size() == 3) {
            CHECK(r.program.segments[0].end == Vec3(10, 0, 0));
            CHECK(r.program.segments[0].line == 2);
        }
    }
}

void testSampleNc(const std::filesystem::path& samples) {
    const dure::nc::NcParseResult r = dure::nc::parseNcFile(samples / "sample.nc");
    CHECK(r.warnings.empty());
    CHECK(r.program.segments.size() == 15);
    CHECK(r.program.count(MoveType::Rapid) == 2);
    CHECK(r.program.count(MoveType::Linear) == 13);
    CHECK(near(r.program.cutLength(), 80.074, 1e-3));
    const Aabb cb = r.program.cutBounds();
    CHECK(near(cb.min.z, 9.8));
    CHECK(near(cb.max.z, 13.0));
    if (!r.program.segments.empty()) {
        CHECK(r.program.segments.front().line == 7);
        CHECK(r.program.segments.front().tool == 1);
    }
}

// 구간을 촘촘히 표본화한 구들의 하면 Z (정확한 계산과 비교하기 위한 기준값)
double sampledSweepZ(const Vec3& start, const Vec3& end, double r, double x, double y, int samples) {
    double best = std::numeric_limits<double>::infinity();
    for (int i = 0; i <= samples; ++i) {
        const double t = static_cast<double>(i) / samples;
        const Vec3 c = start + (end - start) * t + Vec3(0, 0, r);
        const double h2 = r * r - (x - c.x) * (x - c.x) - (y - c.y) * (y - c.y);
        if (h2 < 0.0) continue;
        best = (std::min)(best, c.z - std::sqrt(h2));
    }
    return best;
}

// 점 (x, y)에서 XY 평면에 투영한 구간까지의 거리
double distToSegmentXY(const Vec3& a, const Vec3& b, double x, double y) {
    const double dx = b.x - a.x, dy = b.y - a.y;
    const double len2 = dx * dx + dy * dy;
    double t = 0.0;
    if (len2 > 0.0) {
        t = ((x - a.x) * dx + (y - a.y) * dy) / len2;
        t = (std::max)(0.0, (std::min)(1.0, t));
    }
    return std::hypot(x - (a.x + t * dx), y - (a.y + t * dy));
}

void testBallSweep() {
    using dure::zmap::ballSweepZ;
    const double r = 3.0;

    // 알려진 값: 수평 이동 바로 아래는 끝점 높이, 옆으로 1mm 떨어진 곳은 r - sqrt(r^2 - 1)
    CHECK(near(ballSweepZ(Vec3(0, 0, 10), Vec3(10, 0, 10), r, 5, 0), 10.0));
    CHECK(near(ballSweepZ(Vec3(0, 0, 10), Vec3(10, 0, 10), r, 5, 1), 10.0 + r - std::sqrt(8.0)));
    CHECK(std::isinf(ballSweepZ(Vec3(0, 0, 10), Vec3(10, 0, 10), r, 5, 3.5)));
    CHECK(std::isinf(ballSweepZ(Vec3(0, 0, 10), Vec3(10, 0, 10), r, 14, 0)));

    // 수평, 경사, 급경사, 수직, 길이 0인 구간을 표본화 결과와 비교
    struct Case { Vec3 a, b; };
    const Case cases[] = {
        { Vec3(0, 0, 10), Vec3(10, 0, 10) },
        { Vec3(0, 10, 10), Vec3(5, 5, 9.8) },
        { Vec3(1, 2, 0), Vec3(7, 6, 5) },
        { Vec3(8, 1, 6), Vec3(2, 3, -4) },
        { Vec3(4, 4, 8), Vec3(4.5, 4, 0) },
        { Vec3(5, 5, 10), Vec3(5, 5, 2) },
        { Vec3(5, 5, 3), Vec3(5, 5, 3) },
    };
    const int samples = 20000;
    const double tol = 2e-3; // 표본 간격에서 오는 기준값의 오차 한도
    int compared = 0;
    for (const Case& c : cases) {
        for (int iy = -8; iy <= 28; ++iy) {
            for (int ix = -8; ix <= 28; ++ix) {
                const double x = ix * 0.5 + 0.013;
                const double y = iy * 0.5 - 0.007;
                const double exact = ballSweepZ(c.a, c.b, r, x, y);
                const double approx = sampledSweepZ(c.a, c.b, r, x, y, samples);
                const double dist = distToSegmentXY(c.a, c.b, x, y);
                if (std::isinf(approx)) {
                    // 표본이 닿지 않은 곳은 정확한 계산도 닿지 않거나 윤곽선 바로 위여야 한다.
                    CHECK(std::isinf(exact) || dist > r - 1e-3);
                } else {
                    // 표본화한 구는 공구가 지나간 자리에 포함되므로 정확한 값이 더 높을 수 없다.
                    CHECK(exact <= approx + 1e-9);
                    CHECK(approx - exact < tol);
                    ++compared;
                }
                // 공구 반경 밖은 절대 닿지 않는다.
                if (dist > r + 1e-9) CHECK(std::isinf(exact));
            }
        }
    }
    CHECK(compared > 1000);
}

void testStockAndDesignMap(const std::filesystem::path& samples) {
    const dure::geom::Mesh mesh = dure::io::readStl(samples / "cube.stl");
    const dure::zmap::ZMap stock = dure::zmap::makeStock(mesh.bounds(), 0.5, 2.0);
    CHECK(stock.nx == 21);
    CHECK(stock.ny == 21);
    CHECK(near(stock.x(0), 0.0));
    CHECK(near(stock.x(20), 10.0));
    bool flat = true, uncut = true;
    for (std::size_t i = 0; i < stock.z.size(); ++i) {
        if (!near(stock.z[i], 12.0)) flat = false;
        if (stock.line[i] != 0) uncut = false;
    }
    CHECK(flat);
    CHECK(uncut);

    // 정육면체의 설계 Z-map은 모든 칸이 상면 높이
    const dure::zmap::ZMap design = dure::zmap::makeDesignMap(mesh, stock);
    CHECK(design.sameGrid(stock));
    bool top = true;
    for (double z : design.z) {
        if (!near(z, 10.0)) top = false;
    }
    CHECK(top);

    // 경사면: 가장 높은 Z를 기록하고, 덮이지 않은 칸은 kNoZ로 남는다.
    dure::geom::Mesh ramp;
    ramp.triangles.push_back({ { Vec3(0, 0, 0), Vec3(4, 0, 4), Vec3(0, 4, 0) } });
    ramp.triangles.push_back({ { Vec3(0, 0, -1), Vec3(4, 0, -1), Vec3(0, 4, -1) } });
    const dure::zmap::ZMap grid(0.0, 0.0, 1.0, 5, 5, 0.0);
    const dure::zmap::ZMap rampMap = dure::zmap::makeDesignMap(ramp, grid);
    CHECK(near(rampMap.z[rampMap.index(2, 1)], 2.0));
    CHECK(near(rampMap.z[rampMap.index(4, 0)], 4.0));
    CHECK(rampMap.z[rampMap.index(4, 4)] == dure::zmap::ZMap::kNoZ);

    // 급속 이동은 절삭하지 않고, 절삭 이동은 줄 번호를 남긴다.
    dure::zmap::ZMap map = stock;
    dure::nc::NcProgram prog;
    dure::nc::Segment rapid;
    rapid.start = Vec3(0, 5, 5);
    rapid.end = Vec3(10, 5, 5);
    rapid.type = MoveType::Rapid;
    rapid.line = 3;
    prog.segments.push_back(rapid);
    dure::nc::Tool tool;
    tool.type = dure::nc::ToolType::Ball;
    tool.diameter = 6.0;
    CHECK(dure::zmap::simulate(map, prog, tool) == 0);
    CHECK(map.z == stock.z);

    prog.segments[0].type = MoveType::Linear;
    CHECK(dure::zmap::simulate(map, prog, tool) == 1);
    CHECK(near(map.z[map.index(10, 10)], 5.0));
    CHECK(map.line[map.index(10, 10)] == 3);
    CHECK(near(map.z[map.index(10, 0)], 12.0)); // 공구 반경 밖은 그대로
    CHECK(map.line[map.index(10, 0)] == 0);

    // 더 높은 곳을 지나는 이동은 기존 Z와 줄 번호를 바꾸지 않는다.
    dure::nc::Segment high = prog.segments[0];
    high.start.z = high.end.z = 8.0;
    high.line = 4;
    dure::zmap::cutBall(map, high, 3.0);
    CHECK(near(map.z[map.index(10, 10)], 5.0));
    CHECK(map.line[map.index(10, 10)] == 3);
}

// 작업 2 완료 기준: cube.stl + sample.nc, 볼 엔드밀 지름 6mm
void testSampleVerification(const std::filesystem::path& samples) {
    using dure::verify::CellClass;

    const dure::geom::Mesh mesh = dure::io::readStl(samples / "cube.stl");
    const dure::nc::NcParseResult parsed = dure::nc::parseNcFile(samples / "sample.nc");
    dure::nc::Tool tool;
    tool.type = dure::nc::ToolType::Ball;
    tool.diameter = 6.0;

    dure::zmap::ZMap cut = dure::zmap::makeStock(mesh.bounds(), 0.1, 1.0);
    const dure::zmap::ZMap design = dure::zmap::makeDesignMap(mesh, cut);
    CHECK(dure::zmap::simulate(cut, parsed.program, tool) == 13);
    const dure::verify::DeviationMap dev = dure::verify::computeDeviation(cut, design, 0.01);
    CHECK(dev.noDataCount == 0);
    CHECK(dev.inToleranceCount + dev.excessCount + dev.gougeCount == cut.z.size());

    // 과삭 영역 1개: X5 Y5, 편차 -0.2 mm, NC 줄 번호 20
    const auto gouges = dure::verify::findRegions(dev, cut, CellClass::Gouge);
    CHECK(gouges.size() == 1);
    if (gouges.size() == 1) {
        CHECK(near(gouges[0].x, 5.0, 1e-6));
        CHECK(near(gouges[0].y, 5.0, 1e-6));
        CHECK(near(gouges[0].deviation, -0.2, 1e-6));
        CHECK(near(gouges[0].z, 9.8, 1e-6));
        CHECK(gouges[0].line == 20);
        CHECK(gouges[0].cellCount == dev.gougeCount);
    }

    // 절삭 경로 사이 미삭 높이: 경로 간격 2mm, 반경 3mm의 이론값 r - sqrt(r^2 - 1) = 0.1716 mm
    const double scallop = 3.0 - std::sqrt(8.0);
    CHECK(near(scallop, 0.172, 1e-3));
    const std::size_t mid = cut.index(80, 10); // X8 Y1: 과삭 경로에서 먼 경로 사이 한가운데
    CHECK(near(dev.deviation[mid], scallop, 1e-9));
    CHECK(dev.cls[mid] == CellClass::Excess);

    const auto excess = dure::verify::findRegions(dev, cut, CellClass::Excess);
    CHECK(!excess.empty());
    if (!excess.empty()) {
        CHECK(near(excess.front().deviation, scallop, 1e-9)); // 전체 최대 미삭
    }

    // 경로 바로 아래(X8 Y2)는 편차 0
    CHECK(near(dev.deviation[cut.index(80, 20)], 0.0, 1e-9));
    CHECK(dev.cls[cut.index(80, 20)] == CellClass::InTolerance);
}

} // namespace

int main() {
    try {
        const std::filesystem::path samples = findSamples();
        testVec3();
        testAabb();
        testStl(samples);
        testNcParser();
        testSampleNc(samples);
        testBallSweep();
        testStockAndDesignMap(samples);
        testSampleVerification(samples);
    } catch (const std::exception& e) {
        std::printf("FAILED with exception: %s\n", e.what());
        return 1;
    }

    if (g_failures == 0) {
        std::printf("all tests passed\n");
        return 0;
    }
    std::printf("%d check(s) failed\n", g_failures);
    return 1;
}
