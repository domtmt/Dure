#include "nc/NcParser.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>

#include "nc/HeidenhainParser.h"

namespace dure::nc {

namespace {

// 주소 문자와 숫자로 이루어진 워드 하나 (예: X10.5)
struct Word {
    char letter = 0;
    double value = 0.0;
};

// 괄호 주석, 세미콜론 이후, % 이후를 제거한다.
std::string stripComments(const std::string& line) {
    std::string out;
    out.reserve(line.size());
    int depth = 0;
    for (char c : line) {
        if (c == '(') { ++depth; continue; }
        if (c == ')') { if (depth > 0) --depth; continue; }
        if (depth > 0) continue;
        if (c == ';' || c == '%') break;
        out.push_back(c);
    }
    return out;
}

// pos 위치에서 숫자를 읽는다. 성공하면 pos를 숫자 뒤로 옮긴다.
bool readNumber(const std::string& s, std::size_t& pos, double& value) {
    std::size_t i = pos;
    bool negative = false;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
        negative = s[i] == '-';
        ++i;
    }
    const std::size_t begin = i;
    bool hasDigit = false;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) { ++i; hasDigit = true; }
    if (i < s.size() && s[i] == '.') {
        ++i;
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) { ++i; hasDigit = true; }
    }
    if (!hasDigit) return false;

    double v = 0.0;
    const auto res = std::from_chars(s.data() + begin, s.data() + i, v, std::chars_format::fixed);
    if (res.ec != std::errc()) return false;
    value = negative ? -v : v;
    pos = i;
    return true;
}

// 한 줄을 워드로 분해한다. 숫자가 따르지 않는 문자는 건너뛴다.
std::vector<Word> tokenize(const std::string& text) {
    std::vector<Word> words;
    std::size_t i = 0;
    while (i < text.size()) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (!std::isalpha(c)) { ++i; continue; }
        std::size_t j = i + 1;
        while (j < text.size() && (text[j] == ' ' || text[j] == '\t')) ++j;
        double value = 0.0;
        if (readNumber(text, j, value)) {
            words.push_back(Word{ static_cast<char>(std::toupper(c)), value });
            i = j;
        } else {
            ++i;
        }
    }
    return words;
}

// 이만큼의 줄마다 진행 상황을 알린다.
constexpr std::uint32_t kReportLines = 4096;

// ISO G코드를 해석한다. size는 전체 글자 수(진행률 계산용)다.
NcParseResult parseIso(std::istream& in, std::size_t size, const util::Progress& progress) {
    NcParseResult result;

    geom::Vec3 pos;                    // 현재 위치
    bool hasPos = false;               // 첫 좌표 지령으로 시작 위치가 확정되었는지
    bool absolute = true;              // G90이면 true, G91이면 false
    MoveType motion = MoveType::Rapid; // 모달 이동 종류
    int tool = 0;
    double feed = 0.0;
    bool arcWarned = false;

    std::string line;
    std::uint32_t lineNo = 0; // N 번호가 아니라 파일의 실제 줄 번호
    while (std::getline(in, line)) {
        ++lineNo;
        if (progress && lineNo % kReportLines == 0 && size > 0) {
            const double at = static_cast<double>(in.tellg());
            if (at >= 0.0) util::report(progress, (std::min)(at / static_cast<double>(size), 1.0));
        }
        const std::vector<Word> words = tokenize(stripComments(line));

        bool hasX = false, hasY = false, hasZ = false;
        double x = 0.0, y = 0.0, z = 0.0;

        for (const Word& w : words) {
            switch (w.letter) {
            case 'G': {
                const double rounded = std::round(w.value);
                if (rounded != w.value) break; // G43.1 같은 소수 코드는 무시
                const int code = static_cast<int>(rounded);
                if (code == 0) {
                    motion = MoveType::Rapid;
                } else if (code == 1) {
                    motion = MoveType::Linear;
                } else if (code == 2 || code == 3) {
                    // 원호는 끝점까지의 직선으로 대체
                    motion = MoveType::Linear;
                    if (!arcWarned) {
                        arcWarned = true;
                        result.warnings.push_back(
                            "line " + std::to_string(lineNo)
                            + ": G02/G03 arcs are not supported; replaced by straight lines");
                    }
                } else if (code == 90) {
                    absolute = true;
                } else if (code == 91) {
                    absolute = false;
                }
                break;
            }
            case 'X': hasX = true; x = w.value; break;
            case 'Y': hasY = true; y = w.value; break;
            case 'Z': hasZ = true; z = w.value; break;
            case 'F': feed = w.value; break;
            case 'T': tool = static_cast<int>(w.value); break;
            default: break;
            }
        }

        if (!hasX && !hasY && !hasZ) continue;

        // 지정되지 않은 축은 현재 값 유지. 첫 좌표 지령 전의 현재 값은 0이다.
        geom::Vec3 target = pos;
        if (absolute) {
            if (hasX) target.x = x;
            if (hasY) target.y = y;
            if (hasZ) target.z = z;
        } else {
            if (hasX) target.x += x;
            if (hasY) target.y += y;
            if (hasZ) target.z += z;
        }

        if (!hasPos) {
            // 첫 좌표 지령은 시작 위치만 확정하고 구간을 만들지 않는다.
            hasPos = true;
            pos = target;
            continue;
        }
        if (target == pos) continue; // 이동량이 0인 블록

        Segment seg;
        seg.start = pos;
        seg.end = target;
        seg.type = motion;
        seg.tool = tool;
        seg.feed = (motion == MoveType::Linear) ? feed : 0.0;
        seg.line = lineNo;
        result.program.segments.push_back(seg);
        pos = target;
    }
    return result;
}

} // namespace

NcParseResult parseNc(std::istream& in) {
    // 형식을 알아보려면 앞부분을 먼저 봐야 하므로 전체를 읽어 둔다.
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return parseNcText(text);
}

NcParseResult parseNcText(const std::string& text, const util::Progress& progress) {
    util::report(progress, 0.0);
    NcParseResult result;
    if (isHeidenhain(text)) {
        result = parseHeidenhain(text, progress);
    } else {
        std::istringstream stream(text);
        result = parseIso(stream, text.size(), progress);
    }
    util::report(progress, 1.0);
    return result;
}

NcParseResult parseNcFile(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) {
        throw std::runtime_error("NC: cannot open file: " + path.string());
    }
    return parseNc(file);
}

} // namespace dure::nc
