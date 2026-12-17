// DureEngine, DureCad 테스트. 외부 프레임워크 없이 CHECK 매크로와 실패 횟수로 구성한다.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "cad/DesignReader.h"
#include "geom/Aabb.h"
#include "geom/Mesh.h"
#include "geom/Vec3.h"
#include "io/StlReader.h"
#include "nc/NcParser.h"
#include "nc/Tool.h"
#include "util/Progress.h"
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

void testHeidenhainParser() {
    // 형식 판별, L 블록, FMAX(그 블록만 급속), FQ, M91(위치 모름), 데이텀 이동, 줄 번호
    {
        std::istringstream in(
            "0 BEGIN PGM TEST MM\n"                   // 1
            "; comment L X+99 Y+99 Z+99\n"            // 2
            "1 BLK FORM 0.1 Z X-10 Y-10 Z-5\n"        // 3: 이동이 아니다
            "2 L Z-1.0 FMAX M91\n"                    // 4: 기계 좌표, Z를 모르게 된다
            "3 Q1 = 400 ; PLUNGE\r\n"                 // 5
            "4 FN 0: Q2 = +800\n"                     // 6
            "5 TOOL CALL 7 Z S12000\n"                // 7
            "6 M118 X0.2 Y0.2 Z0.2\n"                 // 8: 이동이 아니다
            "7 L X+0.0 Y+10.0 FMAX\n"                 // 9: Z를 아직 모른다
            "8 L Z+50.0 FMAX\n"                       // 10: 여기서 위치가 확정된다
            "9 L Z+5.0 FQ1\n"                         // 11
            "10 L X+10.0 Y+10.0 Z+4.0 FQ2\n"          // 12
            "11 L IX+5.0\n"                           // 13: 증분, 이송 유지
            "12 L IX+0.0\n"                           // 14: 이동량 0
            "13 CYCL DEF 7.0 DATUM SHIFT\n"           // 15
            "14 CYCL DEF 7.1 X+100.0\n"               // 16
            "15 CYCL DEF 7.2 IZ-1.0\n"                // 17
            "16 L X+1.0 Z+4.0 F250 M3\n"              // 18: (101, 10, 3)
            "17 L Z+50.0 FMAX\n"                      // 19: (101, 10, 49)
            "18 END PGM TEST MM\n"                    // 20
            "19 L X+0.0 Y+0.0 Z+0.0\n");              // 21: END PGM 뒤는 읽지 않는다
        const dure::nc::NcParseResult r = dure::nc::parseNc(in);
        const auto& s = r.program.segments;
        CHECK(r.format == dure::nc::NcFormat::Heidenhain);
        CHECK(r.warnings.empty());
        CHECK(s.size() == 5);
        if (s.size() == 5) {
            CHECK(s[0].start == Vec3(0, 10, 50) && s[0].end == Vec3(0, 10, 5));
            CHECK(s[0].type == MoveType::Linear && s[0].line == 11);
            CHECK(near(s[0].feed, 400.0) && s[0].tool == 7);
            CHECK(s[1].end == Vec3(10, 10, 4) && near(s[1].feed, 800.0));
            CHECK(s[2].end == Vec3(15, 10, 4) && near(s[2].feed, 800.0) && s[2].line == 13);
            CHECK(s[3].end == Vec3(101, 10, 3) && near(s[3].feed, 250.0) && s[3].line == 18);
            CHECK(s[4].end == Vec3(101, 10, 49) && s[4].type == MoveType::Rapid);
        }
    }

    // ISO 프로그램은 하이덴하인으로 보지 않는다
    {
        std::istringstream in("%\nO0001\nG00 X0 Y0 Z0\nG01 X1.\n");
        CHECK(dure::nc::parseNc(in).format == dure::nc::NcFormat::Iso);
    }

    // 원호: CC + C. 반원(반시계), 한 바퀴(시계), 나선, ZX 평면
    {
        std::istringstream in(
            "0 BEGIN PGM ARC MM\n"
            "1 L X+10 Y+0 Z+0 FMAX\n"
            "2 CC X+0 Y+0\n"
            "3 C X-10 Y+0 DR+ F100\n"        // 4: 위쪽(+Y)으로 도는 반원
            "4 C X-10 Y+0 DR-\n"             // 5: 한 바퀴
            "5 C X+10 Y+0 Z-2\n"             // 6: DR 유지(시계), Z가 함께 내려가는 나선
            "6 CC X+0 Z-2\n"                 // 7: ZX 평면
            "7 C X+0 Z+8 DR+\n"              // 8: +Z에서 +X 쪽으로 도는 방향
            "8 END PGM ARC MM\n");
        const dure::nc::NcParseResult r = dure::nc::parseNc(in);
        CHECK(r.warnings.empty());
        double length[9] = {};
        double maxY4 = -1e9, minY6 = 1e9, maxRadiusError = 0.0;
        bool continuous = true;
        const auto& s = r.program.segments;
        for (std::size_t i = 0; i < s.size(); ++i) {
            if (i > 0 && !(s[i].start == s[i - 1].end)) continuous = false;
            if (s[i].line > 8) continue;
            length[s[i].line] += dure::geom::length(s[i].end - s[i].start);
            if (s[i].line == 4) maxY4 = (std::max)(maxY4, s[i].end.y);
            if (s[i].line == 6) minY6 = (std::min)(minY6, s[i].end.y);
            if (s[i].line == 4 || s[i].line == 5) {
                maxRadiusError = (std::max)(maxRadiusError,
                                            std::fabs(std::hypot(s[i].end.x, s[i].end.y) - 10.0));
            }
        }
        const double pi = 3.14159265358979323846;
        CHECK(continuous);
        CHECK(near(length[4], pi * 10.0, 0.01));          // 반원
        CHECK(near(maxY4, 10.0, 0.002));                  // 반시계: +Y 쪽을 지난다
        CHECK(near(length[5], 2.0 * pi * 10.0, 0.01));    // 한 바퀴
        CHECK(near(length[6], std::hypot(pi * 10.0, 2.0), 0.01));
        CHECK(minY6 > -1e-9);                             // 시계 방향으로 (-10,0)에서 +Y 쪽을 지나 (10,0)으로
        CHECK(maxRadiusError < 1e-9);
        // ZX 평면: (10, 0, -2)에서 (0, 0, 8)까지 반경 10. DR+는 Z에서 X 쪽이므로 긴 쪽(3/4 바퀴)이다.
        CHECK(near(length[8], 1.5 * pi * 10.0, 0.01));
        CHECK(!s.empty() && s.back().end == Vec3(0, 0, 8));
        // 현의 오차 0.001 mm: 반경 10이면 반원에 약 112 조각
        std::size_t count4 = 0;
        for (const auto& seg : s) count4 += seg.line == 4;
        CHECK(count4 >= 100 && count4 <= 130);
    }

    // 경고: 기울인 가공면, 반경 보정, 모르는 Q, 이동이 든 레이블 호출. 종류마다 한 번
    {
        std::istringstream in(
            "0 BEGIN PGM WARN MM\n"
            "1 PLANE SPATIAL SPA+0.0 SPB+0.0 SPC+0.0 STAY\n" // 각이 0이면 경고 없음
            "2 PLANE SPATIAL SPA+30.0 SPB+0.0 SPC+0.0 TURN F3000\n"
            "3 L X+0 Y+0 Z+0 FMAX\n"
            "4 LBL 5\n"
            "5 L X+1 RL F100\n"
            "6 L X+2 RR\n"
            "7 LBL 0\n"
            "8 CALL LBL 5 REP 2\n"
            "9 L X+Q99\n"                    // 모르는 Q: X를 모르게 된다
            "10 L Y+5\n"                     // 구간 없음
            "11 L X+3\n"                     // 구간 없음 (여기서 위치 확정)
            "12 L X+4\n"
            "13 END PGM WARN MM\n");
        const dure::nc::NcParseResult r = dure::nc::parseNc(in);
        CHECK(r.warnings.size() == 4);
        CHECK(r.program.segments.size() == 3);
        if (r.program.segments.size() == 3) {
            CHECK(r.program.segments[2].start == Vec3(3, 5, 0));
            CHECK(r.program.segments[2].end == Vec3(4, 5, 0));
        }
    }

    // INCH 프로그램은 mm로 바꾼다
    {
        std::istringstream in(
            "0 BEGIN PGM IN INCH\n"
            "1 L X+0 Y+0 Z+1 FMAX\n"
            "2 L X+2 F10\n");
        const dure::nc::NcParseResult r = dure::nc::parseNc(in);
        CHECK(r.program.segments.size() == 1);
        if (r.program.segments.size() == 1) CHECK(r.program.segments[0].end == Vec3(50.8, 0, 25.4));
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

    // 같은 경로를 하이덴하인 대화형으로 적은 샘플: 구간이 ISO 샘플과 같아야 한다
    const dure::nc::NcParseResult h = dure::nc::parseNcFile(samples / "sample.h");
    CHECK(h.format == dure::nc::NcFormat::Heidenhain);
    CHECK(h.warnings.empty());
    CHECK(h.program.segments.size() == r.program.segments.size());
    if (h.program.segments.size() == r.program.segments.size()) {
        for (std::size_t i = 0; i < r.program.segments.size(); ++i) {
            CHECK(h.program.segments[i].start == r.program.segments[i].start);
            CHECK(h.program.segments[i].end == r.program.segments[i].end);
            CHECK(h.program.segments[i].type == r.program.segments[i].type);
        }
    }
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

// 삼각형이나 격자가 크면 설계 Z-map과 절삭을 여러 스레드로 나눈다.
// 나눠서 계산한 결과가 스레드 하나로 계산한 것과 값 하나 다르지 않아야 한다.
void testParallelMatchesSerial() {
    // 0부터 1 사이의 정해진 순서의 수 (실행할 때마다 같은 값이 나온다)
    std::uint32_t seed = 12345;
    const auto next = [&seed] {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) / 16777216.0;
    };

    // 설계 Z-map: 삼각형 6만 개(여러 스레드)의 결과가, 1만 개씩 나눠(스레드 하나) 만든 뒤
    // 칸마다 높은 쪽을 고른 것과 같아야 한다.
    {
        const dure::zmap::ZMap grid(0.0, 0.0, 0.25, 401, 401, 0.0); // 100 x 100 mm
        dure::geom::Mesh whole;
        std::vector<dure::geom::Mesh> parts(6);
        for (int i = 0; i < 60000; ++i) {
            const Vec3 c(next() * 104.0 - 2.0, next() * 104.0 - 2.0, next() * 30.0); // 일부는 격자 밖
            dure::geom::Triangle t;
            for (Vec3& v : t.v) v = c + Vec3(next() * 3.0 - 1.5, next() * 3.0 - 1.5, next() * 2.0);
            whole.triangles.push_back(t);
            parts[i / 10000].triangles.push_back(t);
        }
        const dure::zmap::ZMap all = dure::zmap::makeDesignMap(whole, grid);
        std::vector<double> expected(all.z.size(), dure::zmap::ZMap::kNoZ);
        for (const dure::geom::Mesh& part : parts) {
            const dure::zmap::ZMap one = dure::zmap::makeDesignMap(part, grid);
            for (std::size_t i = 0; i < expected.size(); ++i) expected[i] = (std::max)(expected[i], one.z[i]);
        }
        CHECK(all.z == expected);
        std::size_t covered = 0;
        for (double z : all.z) covered += z != dure::zmap::ZMap::kNoZ;
        CHECK(covered > all.z.size() / 2); // 비교할 값이 충분히 있다
    }

    // 절삭: 25만 칸 격자(여러 스레드)에서 simulate의 결과가 cutBall을 순서대로 부른 것과 같아야 한다.
    // 같은 칸을 여러 구간이 지나가므로 줄 번호까지 같으려면 구간 순서가 지켜져야 한다.
    {
        dure::nc::NcProgram prog;
        for (int i = 0; i < 3000; ++i) {
            dure::nc::Segment seg;
            seg.start = Vec3(next() * 110.0 - 5.0, next() * 110.0 - 5.0, 5.0 + next() * 4.0);
            seg.end = seg.start + Vec3(next() * 20.0 - 10.0, next() * 20.0 - 10.0, next() * 2.0 - 1.0);
            seg.type = i % 7 == 0 ? MoveType::Rapid : MoveType::Linear;
            seg.line = static_cast<std::uint32_t>(i + 1);
            prog.segments.push_back(seg);
        }
        dure::nc::Tool tool;
        tool.type = dure::nc::ToolType::Ball;
        tool.diameter = 6.0;

        dure::zmap::ZMap parallel(0.0, 0.0, 0.2, 501, 501, 10.0);
        dure::zmap::ZMap serial = parallel;
        const std::size_t cuts = dure::zmap::simulate(parallel, prog, tool);
        std::size_t expectedCuts = 0;
        for (const dure::nc::Segment& seg : prog.segments) {
            if (seg.type != MoveType::Linear) continue;
            dure::zmap::cutBall(serial, seg, 3.0);
            ++expectedCuts;
        }
        CHECK(cuts == expectedCuts);
        CHECK(parallel.z == serial.z);
        CHECK(parallel.line == serial.line);
    }
}

// 절삭(simulate)은 계산량을 줄이려고 구와 원통을 따로, 닿는 범위만 처리한다.
// 그 결과가 칸마다 ballSweepZ를 불러 깎은 것과 Z, 줄 번호 모두 값 하나 다르지 않아야 한다.
void testCutMatchesSweep() {
    std::uint32_t seed = 2468;
    const auto next = [&seed] {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) / 16777216.0;
    };
    const double r = 3.0;

    dure::nc::NcProgram prog;
    std::uint32_t line = 0;
    const auto add = [&](const Vec3& a, const Vec3& b, MoveType type) {
        dure::nc::Segment seg;
        seg.start = a;
        seg.end = b;
        seg.type = type;
        seg.line = ++line;
        prog.segments.push_back(seg);
    };
    // 1. 짧은 구간이 이어지는 곡면 가공 (앞 구간의 끝이 다음 구간의 시작: 시작점의 구를 건너뛰는 경로)
    for (int pass = 0; pass < 5; ++pass) {
        Vec3 p(2.0, 3.0 + pass * 4.1, 9.0);
        add(Vec3(p.x, p.y, 20.0), p, MoveType::Rapid);
        for (int i = 0; i < 90; ++i) {
            const Vec3 q(p.x + 0.29, p.y + 0.05 * std::sin(i * 0.3), 9.0 + 1.5 * std::sin(i * 0.11 + pass));
            add(p, q, MoveType::Linear);
            p = q;
        }
    }
    // 2. 방향이 제각각인 구간: 축 방향, 수직, 길이 0, 가파른 경사, 격자 밖으로 나가는 것
    add(Vec3(5, 5, 8), Vec3(25, 5, 8), MoveType::Linear);      // X 방향
    add(Vec3(12, 2, 8.5), Vec3(12, 22, 7.5), MoveType::Linear); // Y 방향
    add(Vec3(20, 20, 12), Vec3(20, 20, 6), MoveType::Linear);  // 수직
    add(Vec3(8, 18, 7), Vec3(8, 18, 7), MoveType::Linear);     // 길이 0
    add(Vec3(15, 10, 11), Vec3(15.4, 10.3, 5), MoveType::Linear); // 가파른 경사
    add(Vec3(-6, -6, 9), Vec3(40, 35, 6), MoveType::Linear);   // 격자를 가로질러 밖으로
    for (int i = 0; i < 120; ++i) {
        const Vec3 a(next() * 36.0 - 3.0, next() * 36.0 - 3.0, 6.0 + next() * 5.0);
        const Vec3 b = a + Vec3(next() * 8.0 - 4.0, next() * 8.0 - 4.0, next() * 4.0 - 2.0);
        add(a, b, i % 9 == 0 ? MoveType::Rapid : MoveType::Linear);
    }

    dure::nc::Tool tool;
    tool.type = dure::nc::ToolType::Ball;
    tool.diameter = 2.0 * r;
    // 큰 격자(여러 스레드)와 작은 격자(스레드 하나) 모두 본다.
    for (const double cell : { 0.066, 0.25 }) {
        const int n = static_cast<int>(30.0 / cell) + 1;
        dure::zmap::ZMap fast(0.0, 0.0, cell, n, n, 10.0);
        dure::zmap::ZMap reference = fast;
        dure::zmap::simulate(fast, prog, tool);
        for (const dure::nc::Segment& seg : prog.segments) {
            if (seg.type != MoveType::Linear) continue;
            // 공구가 닿을 수 있는 범위(구간의 경계 상자 + 반경)보다 두 칸 넓게만 본다. 그 밖은 ballSweepZ가 무한대다.
            const auto cellOf = [&](double v) { return static_cast<int>(std::floor(v / cell)); };
            const int x0 = (std::max)(0, cellOf((std::min)(seg.start.x, seg.end.x) - r) - 2);
            const int x1 = (std::min)(n - 1, cellOf((std::max)(seg.start.x, seg.end.x) + r) + 3);
            const int y0 = (std::max)(0, cellOf((std::min)(seg.start.y, seg.end.y) - r) - 2);
            const int y1 = (std::min)(n - 1, cellOf((std::max)(seg.start.y, seg.end.y) + r) + 3);
            for (int iy = y0; iy <= y1; ++iy) {
                for (int ix = x0; ix <= x1; ++ix) {
                    const double z = dure::zmap::ballSweepZ(seg.start, seg.end, r, reference.x(ix), reference.y(iy));
                    const std::size_t i = reference.index(ix, iy);
                    if (z < reference.z[i]) {
                        reference.z[i] = z;
                        reference.line[i] = seg.line;
                    }
                }
            }
        }
        CHECK(fast.z == reference.z);
        CHECK(fast.line == reference.line);
        std::size_t cutCells = 0;
        for (std::uint32_t l : fast.line) cutCells += l != 0;
        CHECK(cutCells > fast.line.size() / 3); // 비교할 값이 충분히 있다
    }
}

// 작업 2 완료 기준: cube.stl + sample.nc, 볼 엔드밀 지름 6mm
// 진행 상황 알림: 값이 0에서 1까지 줄어들지 않고 오르는지, 알림을 받아도 결과가 같은지,
// false를 돌려주면 util::Canceled로 그만두는지 본다.
void testProgress(const std::filesystem::path& samples) {
    // 진행 상황을 기록하는 함수. stopAt번째 알림에서 false를 돌려준다 (0이면 끝까지 간다).
    struct Recorder {
        std::vector<double> values;
        std::size_t stopAt = 0;
        dure::util::Progress callback() {
            return [this](double fraction) {
                values.push_back(fraction);
                return stopAt == 0 || values.size() < stopAt;
            };
        }
        bool rising() const {
            if (values.empty() || values.front() != 0.0 || values.back() != 1.0) return false;
            return std::is_sorted(values.begin(), values.end());
        }
    };

    // NC 해석 (ISO): 4096줄마다 알리므로 그보다 긴 프로그램을 만든다.
    {
        std::string text = "G90 G00 X0 Y0 Z10\n";
        for (int i = 1; i <= 20000; ++i) text += "G01 X" + std::to_string(i % 50) + " Y" + std::to_string(i) + " F500\n";
        Recorder rec;
        const dure::nc::NcParseResult withProgress = dure::nc::parseNcText(text, rec.callback());
        std::istringstream in(text);
        const dure::nc::NcParseResult plain = dure::nc::parseNc(in);
        CHECK(rec.rising());
        CHECK(rec.values.size() >= 5);
        CHECK(withProgress.program.segments.size() == plain.program.segments.size());
        CHECK(withProgress.program.segments.size() == 20000);

        Recorder stop;
        stop.stopAt = 3;
        bool canceled = false;
        try {
            dure::nc::parseNcText(text, stop.callback());
        } catch (const dure::util::Canceled&) {
            canceled = true;
        }
        CHECK(canceled);
        CHECK(stop.values.size() == 3);
    }
    // NC 해석 (하이덴하인)
    {
        std::string text = "BEGIN PGM T MM\nL X+0 Y+0 Z+10 FMAX\n";
        for (int i = 1; i <= 10000; ++i) text += "L X+" + std::to_string(i % 50) + " Y+" + std::to_string(i) + " F500\n";
        text += "END PGM T MM\n";
        Recorder rec;
        const dure::nc::NcParseResult r = dure::nc::parseNcText(text, rec.callback());
        CHECK(rec.rising());
        CHECK(rec.values.size() >= 4);
        CHECK(r.format == dure::nc::NcFormat::Heidenhain);
        CHECK(r.program.segments.size() == 10000);
    }
    // STL 읽기
    {
        Recorder rec;
        const dure::geom::Mesh mesh = dure::io::readStl(samples / "cube.stl", rec.callback());
        CHECK(rec.rising());
        CHECK(mesh.triangles.size() == 12);

        Recorder stop;
        stop.stopAt = 1;
        bool canceled = false;
        try {
            dure::io::readStl(samples / "cube.stl", stop.callback());
        } catch (const dure::util::Canceled&) {
            canceled = true;
        }
        CHECK(canceled);
    }
    // 설계 높이: 알림을 받아도 값이 같다
    {
        const dure::geom::Mesh mesh = dure::io::readStl(samples / "cube.stl");
        const dure::zmap::ZMap grid = dure::zmap::makeStock(mesh.bounds(), 0.5, 0.0);
        Recorder rec;
        const dure::zmap::ZMap withProgress = dure::zmap::makeDesignMap(mesh, grid, rec.callback());
        const dure::zmap::ZMap plain = dure::zmap::makeDesignMap(mesh, grid);
        CHECK(rec.rising());
        CHECK(withProgress.z == plain.z);
    }
}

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
    CHECK(dev.uncutCount == 0); // 공구가 윗면 전체를 지나간다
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

    // 공구가 지나지 않은 곳은 미삭이 아니라 미절삭이다: 윗면의 절반(Y 0~4)만 가공하는 프로그램으로 확인한다.
    {
        dure::nc::NcProgram half;
        for (const dure::nc::Segment& seg : parsed.program.segments) {
            if ((std::max)(seg.start.y, seg.end.y) <= 4.0) half.segments.push_back(seg);
        }
        dure::zmap::ZMap halfCut = dure::zmap::makeStock(mesh.bounds(), 0.1, 1.0);
        dure::zmap::simulate(halfCut, half, tool);
        const dure::verify::DeviationMap halfDev = dure::verify::computeDeviation(halfCut, design, 0.01);
        const std::size_t far = halfCut.index(50, 90); // X5 Y9: 마지막 경로(Y4)에서 공구 반경보다 멀다
        CHECK(halfCut.line[far] == 0);
        CHECK(halfDev.cls[far] == CellClass::Uncut);
        CHECK(halfDev.uncutCount > 0);
        CHECK(halfDev.uncutCount + halfDev.inToleranceCount + halfDev.excessCount + halfDev.gougeCount ==
              halfCut.z.size());
        // 미삭 영역에는 미절삭 칸이 섞이지 않는다: 가장 큰 미삭도 소재 여유량(1 mm)보다 작다.
        const auto halfExcess = dure::verify::findRegions(halfDev, halfCut, CellClass::Excess);
        CHECK(!halfExcess.empty());
        if (!halfExcess.empty()) {
            CHECK(halfExcess.front().deviation < 1.0);
            CHECK(halfExcess.front().line != 0);
        }
    }
}

// STEP, IGES 읽기. 예제는 cube.stl과 같은 10 mm 정육면체와, 곡면 확인용 dome.step이다.
void testCadReaders(const std::filesystem::path& samples) {
    using dure::cad::readDesign;

    // 같은 정육면체를 세 형식으로 읽으면 범위와 설계 Z-map이 같아야 한다.
    // cube_inch.step은 인치 단위로 저장한 파일이다. 읽을 때 mm로 바뀌어야 한다.
    const dure::geom::Mesh stl = readDesign(samples / "cube.stl");
    CHECK(stl.triangles.size() == 12);
    const dure::zmap::ZMap grid = dure::zmap::makeStock(stl.bounds(), 0.5, 1.0);
    const dure::zmap::ZMap expected = dure::zmap::makeDesignMap(stl, grid);
    for (const char* name : { "cube.step", "cube.igs", "cube_inch.step" }) {
        const dure::geom::Mesh mesh = readDesign(samples / name);
        CHECK(mesh.triangles.size() == 12); // 평면 6개, 면마다 삼각형 2개
        const Aabb b = mesh.bounds();
        CHECK(near(b.min.x, 0.0, 1e-6) && near(b.min.y, 0.0, 1e-6) && near(b.min.z, 0.0, 1e-6));
        CHECK(near(b.max.x, 10.0, 1e-6) && near(b.max.y, 10.0, 1e-6) && near(b.max.z, 10.0, 1e-6));
        const dure::zmap::ZMap design = dure::zmap::makeDesignMap(mesh, grid);
        bool same = design.z.size() == expected.z.size();
        for (std::size_t i = 0; same && i < design.z.size(); ++i) {
            if (!near(design.z[i], expected.z[i], 1e-6)) same = false;
        }
        CHECK(same);
    }

    // 확장자는 대소문자를 구분하지 않는다. 지원하지 않는 확장자와 없는 파일은 예외.
    {
        const std::filesystem::path upper = std::filesystem::temp_directory_path() / "dure_test_CUBE.STP";
        std::filesystem::copy_file(samples / "cube.step", upper,
                                   std::filesystem::copy_options::overwrite_existing);
        CHECK(readDesign(upper).triangles.size() == 12);
        std::filesystem::remove(upper);
    }
    for (const char* name : { "sample.nc", "no_such_file.step", "no_such_file.igs" }) {
        bool threw = false;
        try {
            readDesign(samples / name);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
    }

    // 곡면: dome.step은 20 x 20 x 5 판 위에 반경 8, 중심 (10, 10, 5)인 구가 얹힌 형상이다.
    // 구 위의 설계 Z가 이론값 5 + sqrt(64 - d^2)에서 허용 오차 안에 있어야 한다.
    {
        dure::cad::TessellationOptions fine;
        fine.chordTolerance = 0.001;
        const dure::geom::Mesh dome = readDesign(samples / "dome.step", fine);
        const Aabb b = dome.bounds();
        CHECK(near(b.max.z, 13.0, 1e-6));
        CHECK(near(b.min.z, -3.0, 1e-6)); // 구의 아래쪽은 판 밑으로 나온다. 검증에는 위에서 보이는 면만 쓰인다

        const dure::zmap::ZMap domeGrid = dure::zmap::makeStock(b, 0.25, 1.0);
        const dure::zmap::ZMap design = dure::zmap::makeDesignMap(dome, domeGrid);
        double worst = 0.0;
        int compared = 0;
        for (int iy = 0; iy < design.ny; ++iy) {
            for (int ix = 0; ix < design.nx; ++ix) {
                const double d = std::hypot(design.x(ix) - 10.0, design.y(iy) - 10.0);
                if (d > 6.0) continue; // 가장자리는 면이 가팔라 Z 오차가 커지므로 제외
                const double exact = 5.0 + std::sqrt(64.0 - d * d);
                worst = (std::max)(worst, std::fabs(design.z[design.index(ix, iy)] - exact));
                ++compared;
            }
        }
        CHECK(compared > 1000);
        // d = 6에서 면의 기울기 때문에 Z 오차는 법선 방향 오차의 8 / sqrt(28) = 1.51배까지 커진다.
        CHECK(worst <= 0.001 * 1.52);

        // 허용 오차를 크게 주면 삼각형 수가 줄어든다.
        dure::cad::TessellationOptions coarse;
        coarse.chordTolerance = 0.1;
        CHECK(readDesign(samples / "dome.step", coarse).triangles.size() < dome.triangles.size());
    }

    // 진행 알림: 단계는 순서대로, 진행률은 줄어들지 않고 1로 끝난다.
    for (const char* name : { "dome.step", "cube.igs", "cube.stl" }) {
        int calls = 0;
        bool ordered = true;
        dure::cad::LoadProgress last;
        readDesign(samples / name, {}, [&](const dure::cad::LoadProgress& p) {
            if (p.fraction < last.fraction - 1e-12) ordered = false;
            if (static_cast<int>(p.stage) < static_cast<int>(last.stage)) ordered = false;
            if (p.fraction < 0.0 || p.fraction > 1.0 + 1e-12) ordered = false;
            last = p;
            ++calls;
            return true;
        });
        CHECK(calls >= 2);
        CHECK(ordered);
        CHECK(near(last.fraction, 1.0, 1e-9));
        CHECK(last.stage == dure::cad::LoadStage::Collect);
    }

    // 취소: 진행 알림 함수가 false를 돌려주면 LoadCanceled가 나온다.
    for (const char* name : { "dome.step", "cube.igs", "cube.stl" }) {
        bool canceled = false;
        try {
            readDesign(samples / name, {}, [](const dure::cad::LoadProgress&) { return false; });
        } catch (const dure::cad::LoadCanceled&) {
            canceled = true;
        }
        CHECK(canceled);
    }
    // 삼각형으로 나누는 도중에 취소해도 곧바로 그만둔다.
    {
        bool canceled = false;
        try {
            readDesign(samples / "dome.step", {}, [](const dure::cad::LoadProgress& p) {
                return p.stage != dure::cad::LoadStage::Tessellate;
            });
        } catch (const dure::cad::LoadCanceled&) {
            canceled = true;
        }
        CHECK(canceled);
    }

    // DesignModel: 한 번 읽은 형상에서 오차를 바꿔 가며 삼각형을 여러 번 만들 수 있다.
    {
        const dure::cad::DesignModel model = dure::cad::DesignModel::load(samples / "dome.step");
        CHECK(model.hasSurfaces());
        dure::cad::TessellationOptions coarse;
        coarse.chordTolerance = 0.05;
        const dure::geom::Mesh rough = model.tessellate(coarse);
        const dure::geom::Mesh fine = model.tessellate();
        CHECK(!rough.triangles.empty());
        CHECK(rough.triangles.size() < fine.triangles.size());
        // 거칠게 나눈 뒤에 정밀하게 나눠도, 처음부터 정밀하게 나눈 것과 같아야 한다.
        CHECK(fine.triangles.size() == readDesign(samples / "dome.step").triangles.size());
        // 다시 거칠게 나누면 처음과 같은 결과가 나온다 (앞의 결과가 남아 섞이지 않는다).
        CHECK(model.tessellate(coarse).triangles.size() == rough.triangles.size());
        // 복사본은 같은 형상을 가리킨다.
        const dure::cad::DesignModel copy = model;
        CHECK(copy.tessellate(coarse).triangles.size() == rough.triangles.size());
    }
    // 변환 결과 저장: 처음에는 변환하고 저장하며, 두 번째는 저장한 것을 읽는다. 삼각형은 같아야 한다.
    {
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "dure_test_cache";
        std::filesystem::remove_all(dir);
        for (const char* name : { "dome.step", "cube.igs" }) {
            const dure::cad::DesignModel first = dure::cad::DesignModel::load(samples / name, {}, dir);
            CHECK(!first.fromCache());
            const dure::cad::DesignModel second = dure::cad::DesignModel::load(samples / name, {}, dir);
            CHECK(second.fromCache());
            CHECK(second.hasSurfaces());
            const dure::geom::Mesh a = first.tessellate(), b = second.tessellate();
            CHECK(a.triangles.size() == b.triangles.size());
            CHECK(near(a.bounds().min.z, b.bounds().min.z) && near(a.bounds().max.z, b.bounds().max.z));
            CHECK(near(a.bounds().min.x, b.bounds().min.x) && near(a.bounds().max.x, b.bounds().max.x));
        }
        // 저장 파일이 깨졌으면 원본을 다시 변환한다.
        for (const auto& item : std::filesystem::directory_iterator(dir)) {
            std::ofstream(item.path(), std::ios::binary | std::ios::trunc) << "broken";
        }
        const dure::cad::DesignModel again = dure::cad::DesignModel::load(samples / "dome.step", {}, dir);
        CHECK(!again.fromCache());
        CHECK(!again.tessellate().triangles.empty());
        // STL은 저장하지 않는다.
        CHECK(!dure::cad::DesignModel::load(samples / "cube.stl", {}, dir).fromCache());
        CHECK(!dure::cad::DesignModel::load(samples / "cube.stl", {}, dir).fromCache());
        // 저장 폴더를 주지 않으면 저장한 것이 있어도 읽지 않는다.
        CHECK(!dure::cad::DesignModel::load(samples / "cube.igs").fromCache());
        std::filesystem::remove_all(dir);
    }
    // 설계 높이: 삼각형을 만들어 격자에 투영한 것과 같고, 저장 폴더를 주면 두 번째부터는 저장한 것을 읽는다.
    {
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "dure_test_cache";
        std::filesystem::remove_all(dir);
        const double cell = 0.25;

        // 저장 폴더 없이 만든 것이 기준이다. 삼각형을 직접 만들어 투영한 것과 같아야 한다.
        const dure::cad::DesignModel plain = dure::cad::DesignModel::load(samples / "dome.step");
        const dure::cad::DesignHeights reference = plain.heights(cell);
        CHECK(!reference.fromCache);
        const dure::geom::Mesh mesh = plain.tessellate();
        const dure::zmap::ZMap stock = dure::zmap::makeStock(mesh.bounds(), cell, 1.0);
        CHECK(reference.map.sameGrid(stock)); // 소재와 같은 격자
        CHECK(reference.map.z == dure::zmap::makeDesignMap(mesh, stock).z);
        CHECK(reference.map.line.empty());
        CHECK(reference.triangles == mesh.triangles.size());
        CHECK(near(reference.bounds.max.z, 13.0, 1e-6));

        const dure::cad::DesignModel model = dure::cad::DesignModel::load(samples / "dome.step", {}, dir);
        const dure::cad::DesignHeights first = model.heights(cell);
        CHECK(!first.fromCache);
        CHECK(first.map.z == reference.map.z);
        // 같은 조건으로 다시 부르면 저장한 것을 읽고, 내용은 그대로다. 프로그램을 다시 실행한 경우도 같다.
        for (const dure::cad::DesignModel& m : { model, dure::cad::DesignModel::load(samples / "dome.step", {}, dir) }) {
            const dure::cad::DesignHeights again = m.heights(cell);
            CHECK(again.fromCache);
            CHECK(again.map.sameGrid(first.map));
            CHECK(again.map.z == first.map.z);
            CHECK(again.triangles == first.triangles);
            CHECK(again.bounds.min == first.bounds.min && again.bounds.max == first.bounds.max);
        }
        // 격자 간격이나 오차가 다르면 저장한 것을 쓰지 않는다.
        CHECK(!model.heights(0.5).fromCache);
        dure::cad::TessellationOptions coarse;
        coarse.chordTolerance = 0.05;
        CHECK(!model.heights(cell, coarse).fromCache);
        CHECK(model.heights(cell).fromCache); // 다른 조건으로 만든 뒤에도 처음 것은 남아 있다
        // 저장 파일이 깨졌으면 다시 계산한다.
        for (const auto& item : std::filesystem::directory_iterator(dir)) {
            if (item.path().extension() != ".dheight") continue;
            std::ofstream(item.path(), std::ios::binary | std::ios::trunc) << "broken";
        }
        const dure::cad::DesignHeights rebuilt = model.heights(cell);
        CHECK(!rebuilt.fromCache);
        CHECK(rebuilt.map.z == reference.map.z);

        // STL은 파일의 삼각형을 그대로 투영하고, 저장하지 않는다.
        const dure::cad::DesignModel stlModel = dure::cad::DesignModel::load(samples / "cube.stl", {}, dir);
        const dure::cad::DesignHeights cube = stlModel.heights(0.5);
        CHECK(!cube.fromCache && !stlModel.heights(0.5).fromCache);
        CHECK(cube.triangles == 12 && cube.map.nx == 21 && cube.map.ny == 21);
        bool top = true;
        for (double z : cube.map.z) top = top && near(z, 10.0);
        CHECK(top);

        // 진행 알림은 줄어들지 않고 1로 끝나며, false를 돌려주면 그만둔다.
        double lastFraction = 0.0;
        bool ordered = true;
        plain.heights(cell, {}, [&](const dure::cad::LoadProgress& p) {
            if (p.fraction < lastFraction - 1e-12) ordered = false;
            lastFraction = p.fraction;
            return true;
        });
        CHECK(ordered && near(lastFraction, 1.0, 1e-9));
        bool canceled = false;
        try {
            plain.heights(cell, {}, [](const dure::cad::LoadProgress&) { return false; });
        } catch (const dure::cad::LoadCanceled&) {
            canceled = true;
        }
        CHECK(canceled);
        std::filesystem::remove_all(dir);
    }
    // STL은 삼각형을 그대로 보관하므로 오차와 관계없이 같은 삼각형이 나온다.
    {
        const dure::cad::DesignModel model = dure::cad::DesignModel::load(samples / "cube.stl");
        CHECK(!model.hasSurfaces());
        dure::cad::TessellationOptions coarse;
        coarse.chordTolerance = 0.05;
        CHECK(model.tessellate(coarse).triangles.size() == 12);
        CHECK(model.tessellate().triangles.size() == 12);
    }
}

} // namespace

int main() {
    try {
        const std::filesystem::path samples = findSamples();
        testVec3();
        testAabb();
        testStl(samples);
        testNcParser();
        testHeidenhainParser();
        testSampleNc(samples);
        testBallSweep();
        testStockAndDesignMap(samples);
        testParallelMatchesSerial();
        testCutMatchesSweep();
        testProgress(samples);
        testSampleVerification(samples);
        testCadReaders(samples);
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
