// 외부 의존성 없는 최소 테스트 실행기.
// 폐쇄망에서도 바로 빌드되도록 M1까지는 테스트 프레임워크를 쓰지 않음.

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <sstream>
#include <string>

#include "dure/cutdiff/NcParser.h"
#include "dure/geom/Aabb.h"
#include "dure/io/StlReader.h"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            ++g_failures;                                                  \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);    \
        }                                                                  \
    } while (0)

bool near(double a, double b, double eps = 1e-9) { return std::fabs(a - b) <= eps; }

void testAabb() {
    dure::geom::Aabb a;
    CHECK(!a.valid());
    a.expand({0, 0, 0});
    a.expand({10, 5, 2});
    CHECK(a.valid());
    CHECK(near(a.size().x, 10) && near(a.size().y, 5) && near(a.size().z, 2));

    dure::geom::Aabb far;
    far.expand({20, 20, 20});
    far.expand({30, 30, 30});
    CHECK(!a.overlaps(far));
}

void testStlAscii() {
    const auto path = std::filesystem::path(DURE_SAMPLES_DIR) / "cube.stl";
    const auto mesh = dure::io::readStl(path);
    CHECK(mesh.triangles.size() == 12);
    const auto b = mesh.bounds();
    CHECK(near(b.min.x, 0) && near(b.min.y, 0) && near(b.min.z, 0));
    CHECK(near(b.max.x, 10) && near(b.max.y, 10) && near(b.max.z, 10));
}

void testNcParser() {
    std::istringstream in(
        "%\n"
        "O1000 (SAMPLE)\n"
        "G90 G00 X0 Y0 Z50. T1\n"   // 3행: 시작 위치 확정, 구간 없음
        "G01 Z-1. F500\n"           // 4행: 직선
        "X10. (comment X99)\n"      // 5행: 모달 G01
        "G91 X5.\n"                 // 6행: 증분
        "G90 G02 X20. Y5. I2.5\n"   // 7행: 원호, 직선 대체와 경고
        "G00 Z50. ; retract\n"      // 8행: 급속
        "M30\n"
        "%\n");
    const auto r = dure::cutdiff::parseNc(in);
    const auto& s = r.program.segments;

    CHECK(s.size() == 5);
    if (s.size() == 5) {
        CHECK(s[0].line == 4 && s[0].type == dure::cutdiff::MoveType::Linear);
        CHECK(near(s[0].start.z, 50) && near(s[0].end.z, -1));
        CHECK(near(s[1].end.x, 10));
        CHECK(near(s[2].end.x, 15));
        CHECK(near(s[3].end.x, 20) && near(s[3].end.y, 5));
        CHECK(s[4].type == dure::cutdiff::MoveType::Rapid && s[4].line == 8);
        CHECK(s[0].toolNumber == 1 && near(s[0].feed, 500));
    }
    CHECK(r.warnings.size() == 1);
    CHECK(r.program.count(dure::cutdiff::MoveType::Linear) == 4);

    const auto b = r.program.cutBounds();
    CHECK(near(b.min.z, -1) && near(b.max.x, 20));
}

}  // namespace

int main() {
    testAabb();
    testStlAscii();
    testNcParser();

    if (g_failures == 0) {
        std::printf("all tests passed\n");
        return 0;
    }
    std::printf("%d check(s) failed\n", g_failures);
    return 1;
}
