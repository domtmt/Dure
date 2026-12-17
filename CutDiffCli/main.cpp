// cutdiff: 설계 형상(STL, STEP, IGES)과 NC 코드를 읽어 가공 후 형상을 Z-map으로 계산하고,
// 설계 대비 미삭(+)과 과삭(-)을 NC 줄 번호와 함께 출력한다.

#include <charconv>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>
#include <vector>

#include "cad/DesignReader.h"
#include "geom/Aabb.h"
#include "nc/NcParser.h"
#include "nc/Tool.h"
#include "verify/Deviation.h"
#include "zmap/BallCut.h"
#include "zmap/ZMap.h"

namespace {

// 명령줄 사용법 오류. 사용법을 출력하고 2를 반환한다.
struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Options {
    std::string designPath;
    std::string ncPath;
    bool hasTool = false;
    dure::nc::Tool tool;
    double cell = 0.1;      // 격자 간격 (mm)
    double tolerance = 0.01; // 공차 (mm)
    double stock = 1.0;     // 소재 여유량 (mm)
    dure::cad::TessellationOptions tessellation; // STEP, IGES 곡면을 삼각형으로 나누는 오차
};

void printUsage() {
    std::fprintf(stderr,
        "usage: cutdiff <design.stl|.stp|.step|.igs|.iges> <program.nc|.h> [options]\n"
        "options:\n"
        "  --tool ball:<diameter>  ball end mill diameter in mm; enables verification\n"
        "  --cell <mm>             grid spacing (default 0.1)\n"
        "  --tol <mm>              tolerance (default 0.01)\n"
        "  --stock <mm>            stock allowance above the design top (default 1.0)\n"
        "  --chord <mm>            STEP/IGES surface-to-triangle tolerance (default 0.001)\n");
}

double parseNumber(const std::string& text, const char* what) {
    double v = 0.0;
    const char* first = text.data();
    const char* last = first + text.size();
    const auto res = std::from_chars(first, last, v);
    if (res.ec != std::errc() || res.ptr != last) {
        throw UsageError(std::string("invalid ") + what + ": " + text);
    }
    return v;
}

// "ball:6" 형식의 공구 지정을 해석한다.
dure::nc::Tool parseTool(const std::string& spec) {
    const std::size_t colon = spec.find(':');
    if (colon == std::string::npos) {
        throw UsageError("invalid tool (expected ball:<diameter>): " + spec);
    }
    const std::string kind = spec.substr(0, colon);
    if (kind != "ball") {
        throw UsageError("unsupported tool type (only ball is supported): " + kind);
    }
    dure::nc::Tool tool;
    tool.type = dure::nc::ToolType::Ball;
    tool.diameter = parseNumber(spec.substr(colon + 1), "tool diameter");
    if (!(tool.diameter > 0.0)) {
        throw UsageError("tool diameter must be positive: " + spec);
    }
    tool.cornerRadius = tool.radius();
    return tool;
}

Options parseArgs(int argc, char** argv) {
    Options opt;
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg.rfind("--", 0) != 0) {
            positional.push_back(arg);
            continue;
        }
        if (i + 1 >= argc) throw UsageError("missing value for " + arg);
        const std::string value = argv[++i];
        if (arg == "--tool") {
            opt.tool = parseTool(value);
            opt.hasTool = true;
        } else if (arg == "--cell") {
            opt.cell = parseNumber(value, "cell size");
            if (!(opt.cell > 0.0)) throw UsageError("cell size must be positive");
        } else if (arg == "--tol") {
            opt.tolerance = parseNumber(value, "tolerance");
            if (opt.tolerance < 0.0) throw UsageError("tolerance must not be negative");
        } else if (arg == "--stock") {
            opt.stock = parseNumber(value, "stock allowance");
            if (opt.stock < 0.0) throw UsageError("stock allowance must not be negative");
        } else if (arg == "--chord") {
            opt.tessellation.chordTolerance = parseNumber(value, "chord tolerance");
            if (!(opt.tessellation.chordTolerance > 0.0)) throw UsageError("chord tolerance must be positive");
        } else {
            throw UsageError("unknown option: " + arg);
        }
    }
    if (positional.size() != 2) throw UsageError("expected <design file> <program.nc>");
    opt.designPath = positional[0];
    opt.ncPath = positional[1];
    return opt;
}

void printBounds(const char* label, const dure::geom::Aabb& b) {
    if (!b.valid()) {
        std::printf("%s: (empty)\n", label);
        return;
    }
    std::printf("%s: X[%.3f, %.3f] Y[%.3f, %.3f] Z[%.3f, %.3f]\n", label,
                b.min.x, b.max.x, b.min.y, b.max.y, b.min.z, b.max.z);
}

// Z-map 절삭과 편차 계산 결과를 출력한다.
void runVerification(const Options& opt, const dure::geom::Mesh& mesh,
                     const dure::nc::NcProgram& prog) {
    using dure::verify::CellClass;

    dure::zmap::ZMap cut = dure::zmap::makeStock(mesh.bounds(), opt.cell, opt.stock);
    const double stockTop = cut.z.empty() ? 0.0 : cut.z.front();
    const dure::zmap::ZMap design = dure::zmap::makeDesignMap(mesh, cut);
    const std::size_t cuts = dure::zmap::simulate(cut, prog, opt.tool);

    const dure::verify::DeviationMap dev =
        dure::verify::computeDeviation(cut, design, opt.tolerance);
    const std::vector<dure::verify::Region> gouges =
        dure::verify::findRegions(dev, cut, CellClass::Gouge);
    const std::vector<dure::verify::Region> excess =
        dure::verify::findRegions(dev, cut, CellClass::Excess);

    std::printf("verification:\n");
    std::printf("  tool: ball D%.3f mm\n", opt.tool.diameter);
    std::printf("  grid: %d x %d, cell %.3f mm, stock top Z %.3f, tolerance %.3f mm\n",
                cut.nx, cut.ny, cut.cell, stockTop, opt.tolerance);
    std::printf("  cut segments: %zu\n", cuts);
    std::printf("  cells: in tolerance %zu, excess %zu, gouge %zu, uncut %zu, no design %zu\n",
                dev.inToleranceCount, dev.excessCount, dev.gougeCount, dev.uncutCount, dev.noDataCount);

    if (excess.empty()) {
        std::printf("  excess: none\n");
    } else {
        const dure::verify::Region& e = excess.front(); // 편차가 큰 순서로 정렬되어 있음
        std::printf("  excess regions: %zu, max %+.3f mm at X%.3f Y%.3f",
                    excess.size(), e.deviation, e.x, e.y);
        if (e.line != 0) std::printf(" (NC line %u)\n", e.line);
        else std::printf(" (uncut)\n");
    }

    std::printf("  gouge regions: %zu\n", gouges.size());
    for (std::size_t i = 0; i < gouges.size(); ++i) {
        const dure::verify::Region& g = gouges[i];
        std::printf("    #%zu: max %+.3f mm at X%.3f Y%.3f Z%.3f, NC line %u, %zu cells\n",
                    i + 1, g.deviation, g.x, g.y, g.z, g.line, g.cellCount);
    }
}

} // namespace

int main(int argc, char** argv) {
    Options opt;
    try {
        opt = parseArgs(argc, argv);
    } catch (const UsageError& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        printUsage();
        return 2;
    }

    try {
        using dure::nc::MoveType;

        const dure::geom::Mesh mesh = dure::cad::readDesign(opt.designPath, opt.tessellation);
        const dure::nc::NcParseResult parsed = dure::nc::parseNcFile(opt.ncPath);
        const dure::nc::NcProgram& prog = parsed.program;

        std::printf("design: %s\n", opt.designPath.c_str());
        std::printf("  triangles: %zu\n", mesh.triangles.size());
        printBounds("  bounds", mesh.bounds());

        std::printf("program: %s\n", opt.ncPath.c_str());
        std::printf("  format: %s\n",
                    parsed.format == dure::nc::NcFormat::Heidenhain ? "Heidenhain conversational" : "ISO G-code");
        std::printf("  segments: %zu (rapid %zu, linear %zu)\n", prog.segments.size(),
                    prog.count(MoveType::Rapid), prog.count(MoveType::Linear));
        std::printf("  cut length: %.3f mm\n", prog.cutLength());
        printBounds("  cut bounds", prog.cutBounds());

        std::printf("warnings: %zu\n", parsed.warnings.size());
        for (const std::string& w : parsed.warnings) {
            std::printf("  %s\n", w.c_str());
        }

        if (opt.hasTool) {
            runVerification(opt, mesh, prog);
        } else {
            std::printf("verification: skipped (specify --tool ball:<diameter>)\n");
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
