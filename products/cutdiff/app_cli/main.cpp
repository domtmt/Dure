// cutdiff 명령행 프로그램 (M1)
// 설계 STL과 NC 파일을 읽어 요약 정보를 출력.
// 콘솔 코드페이지 문제를 피하기 위해 출력 문자열은 영문으로 작성.

#include <cstdio>
#include <exception>

#include "dure/cutdiff/NcParser.h"
#include "dure/io/StlReader.h"

namespace {

void printBounds(const char* label, const dure::geom::Aabb& b) {
    if (!b.valid()) {
        std::printf("  %-12s (empty)\n", label);
        return;
    }
    const auto s = b.size();
    std::printf("  %-12s X[%.3f, %.3f] Y[%.3f, %.3f] Z[%.3f, %.3f]  size %.3f x %.3f x %.3f mm\n",
                label, b.min.x, b.max.x, b.min.y, b.max.y, b.min.z, b.max.z, s.x, s.y, s.z);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::printf("Dure CutDiff 0.1.0\nusage: cutdiff <design.stl> <program.nc>\n");
        return 2;
    }

    try {
        const auto mesh = dure::io::readStl(argv[1]);
        std::printf("[design] %s\n", argv[1]);
        std::printf("  triangles    %zu\n", mesh.triangles.size());
        printBounds("bounds", mesh.bounds());

        const auto nc = dure::cutdiff::parseNcFile(argv[2]);
        const auto& prog = nc.program;
        std::printf("[program] %s\n", argv[2]);
        std::printf("  segments     %zu (rapid %zu, linear %zu)\n", prog.segments.size(),
                    prog.count(dure::cutdiff::MoveType::Rapid),
                    prog.count(dure::cutdiff::MoveType::Linear));
        std::printf("  cut length   %.3f mm\n", prog.cutLength());
        printBounds("cut bounds", prog.cutBounds());

        for (const auto& w : nc.warnings) std::printf("  warning      %s\n", w.c_str());
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
