#include "dure/cutdiff/NcParser.h"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <istream>
#include <stdexcept>
#include <string>

namespace dure::cutdiff {
namespace {

// 괄호 주석과 세미콜론 이후를 제거.
std::string stripComments(const std::string& raw) {
    std::string out;
    int depth = 0;
    for (char c : raw) {
        if (c == ';') break;
        if (c == '(') {
            ++depth;
            continue;
        }
        if (c == ')') {
            if (depth > 0) --depth;
            continue;
        }
        if (depth == 0) out.push_back(c);
    }
    return out;
}

}  // namespace

NcParseResult parseNc(std::istream& in) {
    NcParseResult result;

    // 모달 상태
    geom::Vec3 pos;
    bool hasPos = false;   // 첫 좌표 지령 전까지 현재 위치 미확정
    bool absolute = true;  // G90
    int motion = 0;        // 0: 급속, 1: 직선
    int tool = 0;
    double feed = 0.0;
    bool arcWarned = false;

    std::string raw;
    std::uint32_t lineNo = 0;
    while (std::getline(in, raw)) {
        ++lineNo;
        const std::string text = stripComments(raw);

        geom::Vec3 target = pos;
        bool hasAxis = false;

        const char* p = text.c_str();
        while (*p != '\0') {
            const unsigned char ch = static_cast<unsigned char>(*p);
            if (ch == '%') break;
            if (!std::isalpha(ch)) {
                ++p;
                continue;
            }
            const char letter = static_cast<char>(std::toupper(ch));
            ++p;

            char* end = nullptr;
            const double value = std::strtod(p, &end);
            if (end == p) continue;  // 숫자가 따르지 않는 문자
            p = end;

            switch (letter) {
                case 'G': {
                    const long g = std::lround(value);
                    if (g == 0 || g == 1) {
                        motion = static_cast<int>(g);
                    } else if (g == 2 || g == 3) {
                        motion = 1;
                        if (!arcWarned) {
                            result.warnings.push_back(
                                "line " + std::to_string(lineNo) +
                                ": G02/G03 arc replaced by a straight move (not supported yet)");
                            arcWarned = true;
                        }
                    } else if (g == 90) {
                        absolute = true;
                    } else if (g == 91) {
                        absolute = false;
                    }
                    break;
                }
                case 'X':
                    target.x = absolute ? value : pos.x + value;
                    hasAxis = true;
                    break;
                case 'Y':
                    target.y = absolute ? value : pos.y + value;
                    hasAxis = true;
                    break;
                case 'Z':
                    target.z = absolute ? value : pos.z + value;
                    hasAxis = true;
                    break;
                case 'F':
                    feed = value;
                    break;
                case 'T':
                    tool = static_cast<int>(std::lround(value));
                    break;
                default:
                    break;
            }
        }

        if (!hasAxis) continue;
        if (!hasPos) {
            // 첫 좌표 지령은 시작 위치만 확정하고 구간을 만들지 않음.
            pos = target;
            hasPos = true;
            continue;
        }
        if (target == pos) continue;

        Segment seg;
        seg.start = pos;
        seg.end = target;
        seg.type = (motion == 0) ? MoveType::Rapid : MoveType::Linear;
        seg.toolNumber = tool;
        seg.feed = feed;
        seg.line = lineNo;
        result.program.segments.push_back(seg);
        pos = target;
    }
    return result;
}

NcParseResult parseNcFile(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("NC: cannot open file: " + path.string());
    return parseNc(file);
}

}  // namespace dure::cutdiff
