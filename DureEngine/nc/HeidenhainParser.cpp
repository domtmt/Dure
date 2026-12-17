#include "nc/HeidenhainParser.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <vector>

namespace dure::nc {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kInchToMm = 25.4;

// 원호 하나를 나누는 직선 수의 상한 (반경이 아주 큰 원호에서 구간이 지나치게 늘지 않게)
constexpr int kMaxArcSegments = 20000;

// 주석(; 이후)과 줄 앞의 블록 번호, 블록 건너뛰기 표시(/)를 떼고 대문자로 바꾼 뒤 낱말로 나눈다.
// 따옴표 안(레이블 이름 등)은 한 낱말로 둔다.
std::vector<std::string> splitBlock(const std::string& line) {
    std::string text = line.substr(0, line.find(';'));
    for (char& c : text) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (c == '\r' || c == '\t' || c == '~') c = ' '; // ~는 다음 줄로 이어진다는 표시
    }

    std::vector<std::string> words;
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] == ' ') { ++i; continue; }
        std::size_t j = i;
        if (text[i] == '"') {
            j = text.find('"', i + 1);
            j = (j == std::string::npos) ? text.size() : j + 1;
        } else {
            while (j < text.size() && text[j] != ' ') ++j;
        }
        words.push_back(text.substr(i, j - i));
        i = j;
    }

    // 블록 번호: 맨 앞의 숫자만으로 된 낱말. 그 뒤의 "/"(블록 건너뛰기)도 뗀다.
    if (!words.empty() && std::all_of(words[0].begin(), words[0].end(),
                                      [](char c) { return std::isdigit(static_cast<unsigned char>(c)); })) {
        words.erase(words.begin());
    }
    if (!words.empty() && words[0][0] == '/') {
        words[0].erase(0, 1);
        if (words[0].empty()) words.erase(words.begin());
    }
    return words;
}

// 낱말 전체가 숫자이면 읽는다. 부호(+, -)와 소수점 쉼표(10,5)를 받는다.
bool parseNumber(std::string text, double& value) {
    std::replace(text.begin(), text.end(), ',', '.');
    bool negative = false;
    std::size_t begin = 0;
    if (!text.empty() && (text[0] == '+' || text[0] == '-')) {
        negative = text[0] == '-';
        begin = 1;
    }
    if (begin >= text.size()) return false;
    double v = 0.0;
    const char* first = text.data() + begin;
    const char* last = text.data() + text.size();
    const auto res = std::from_chars(first, last, v, std::chars_format::fixed);
    if (res.ec != std::errc() || res.ptr != last) return false;
    value = negative ? -v : v;
    return true;
}

// 해석 도중의 상태와 블록별 처리
class Parser {
public:
    NcParseResult run(const std::string& text, const util::Progress& progress) {
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line)) {
            ++lineNo_;
            // 4096줄마다, 읽은 위치로 진행 상황을 알린다.
            if (progress && lineNo_ % 4096 == 0) {
                const double at = static_cast<double>(in.tellg());
                if (at >= 0.0) util::report(progress, (std::min)(at / static_cast<double>(text.size()), 1.0));
            }
            const std::vector<std::string> words = splitBlock(line);
            if (words.empty()) continue;
            if (words[0] == "END" && words.size() > 1 && words[1] == "PGM") break;
            block(words);
        }
        return std::move(result_);
    }

private:
    // 같은 종류의 경고는 한 번만 남긴다. 처음 나온 줄 번호를 붙인다.
    void warn(const std::string& key, const std::string& message) {
        if (!warned_.insert(key).second) return;
        result_.warnings.push_back("line " + std::to_string(lineNo_) + ": " + message);
    }

    // "+12.5", "-Q5", "Q121" 같은 값을 읽는다. 값을 모르는 Q 파라미터이면 false.
    bool value(const std::string& text, double& out) {
        if (parseNumber(text, out)) return true;
        std::size_t i = 0;
        double sign = 1.0;
        if (i < text.size() && (text[i] == '+' || text[i] == '-')) sign = text[i++] == '-' ? -1.0 : 1.0;
        if (i < text.size() && text[i] == 'Q') {
            double number = 0.0;
            if (parseNumber(text.substr(i + 1), number)) {
                const auto it = q_.find(static_cast<int>(number));
                if (it != q_.end()) {
                    out = sign * it->second;
                    return true;
                }
            }
        }
        return false;
    }

    // 블록에서 축 낱말 하나 (예: X+10.5, IZ-2, Y+Q7)
    struct AxisWord {
        int axis = 0;          // 0 = X, 1 = Y, 2 = Z
        bool incremental = false;
        bool known = false;    // 값을 읽었는지 (모르는 Q 파라미터이면 false)
        double value = 0.0;
    };
    bool axisWord(const std::string& word, AxisWord& out) {
        std::size_t i = 0;
        out = AxisWord{};
        if (word.size() >= 2 && word[0] == 'I' && (word[1] == 'X' || word[1] == 'Y' || word[1] == 'Z')) {
            out.incremental = true;
            i = 1;
        }
        if (i >= word.size() || word[i] < 'X' || word[i] > 'Z') return false;
        out.axis = word[i] - 'X';
        const std::string rest = word.substr(i + 1);
        if (rest.empty()) return false;
        out.known = value(rest, out.value);
        if (!out.known) {
            // 숫자도 Q 파라미터도 아니면 축 낱말이 아니다 (예: 공구 축을 뜻하는 "Z"는 rest가 비어 위에서 걸러진다).
            const std::size_t q = rest.find('Q');
            if (q == std::string::npos || q > 1) return false;
            warn("unknown-q", "Q parameter with unknown value in a coordinate (" + word +
                              "); the position is treated as unknown until the axis is programmed again");
        }
        return true;
    }

    void block(const std::vector<std::string>& w) {
        const std::string& key = w[0];
        if (key == "L" || key == "LN") {
            line(w, 1);
        } else if (key == "C") {
            arc(w);
        } else if (key == "CC") {
            circleCenter(w);
        } else if (key == "CR" || key == "CT") {
            warn("arc-" + key, key + " arcs are not supported; replaced by straight lines");
            line(w, 1);
        } else if (key == "LP" || key == "CP" || key == "CTP") {
            warn("polar", "polar coordinate moves (" + key + ") are not supported; skipped");
            known_[0] = known_[1] = known_[2] = false;
        } else if (key == "RND" || key == "CHF" || key == "APPR" || key == "DEP") {
            warn("contour-" + key, key + " is not supported; ignored");
            if (key == "APPR" || key == "DEP") known_[0] = known_[1] = known_[2] = false;
        } else if (key == "BEGIN") {
            if (std::find(w.begin(), w.end(), "INCH") != w.end()) scale_ = kInchToMm;
        } else if (key == "TOOL" && w.size() > 2 && w[1] == "CALL") {
            double number = 0.0;
            if (parseNumber(w[2], number)) tool_ = static_cast<int>(number);
            for (std::size_t i = 3; i < w.size(); ++i) {
                if (w[i] == "X" || w[i] == "Y") {
                    warn("tool-axis", "tool axis " + w[i] + " is not supported; Z is assumed");
                }
            }
        } else if (key == "CYCL" && w.size() > 2 && w[1] == "DEF") {
            cycle(w);
        } else if (key == "PLANE") {
            plane(w);
        } else if (key == "LBL" && w.size() > 1) {
            label_ = (w[1] == "0") ? std::string() : w[1];
        } else if (key == "CALL" && w.size() > 2) {
            if (w[1] == "LBL" && labelsWithMoves_.count(w[2])) {
                warn("call-lbl", "CALL LBL " + w[2] + " repeats a label that contains moves; "
                                 "the moves are simulated only once");
            } else if (w[1] == "PGM") {
                warn("call-pgm", "CALL PGM is not supported; the called program is skipped");
            }
        } else if (key == "FN" || key[0] == 'Q') {
            assignment(w);
        }
        // 그 밖의 블록(M, STOP, BLK FORM, TCH PROBE 등)은 위치를 바꾸지 않는다.
        // M118 X.. Y.. Z..처럼 좌표처럼 보이는 낱말이 있어도 L, C 블록이 아니면 이동이 아니다.
    }

    // Qn = 값, FN 0: Qn = 값. 오른쪽이 숫자 하나가 아니면(계산식 등) 그 파라미터는 모르는 값이 된다.
    void assignment(const std::vector<std::string>& w) {
        std::string text;
        for (const std::string& part : w) text += part;
        const std::size_t q = text.find('Q');
        const std::size_t eq = text.find('=');
        if (q == std::string::npos || eq == std::string::npos || eq < q) return;
        if (text.compare(0, 2, "FN") == 0 && text.compare(0, 4, "FN0:") != 0) {
            // FN 0 이외의 함수(계산, SYSREAD 등)가 값을 넣는 파라미터는 알 수 없다. 분기(IF)는 대입이 아니다.
            double number = 0.0;
            if (text.find("IF") == std::string::npos && parseNumber(text.substr(q + 1, eq - q - 1), number)) {
                q_.erase(static_cast<int>(number));
            }
            return;
        }
        double number = 0.0, v = 0.0;
        if (!parseNumber(text.substr(q + 1, eq - q - 1), number)) return;
        if (parseNumber(text.substr(eq + 1), v)) q_[static_cast<int>(number)] = v;
        else q_.erase(static_cast<int>(number));
    }

    // CYCL DEF 7.x: 데이텀 이동. 좌표 변환 사이클은 경고만 남긴다.
    void cycle(const std::vector<std::string>& w) {
        double number = 0.0;
        if (!parseNumber(w[2], number)) return;
        const int cycle = static_cast<int>(number);
        if (cycle == 7) {
            for (std::size_t i = 3; i < w.size(); ++i) {
                AxisWord a;
                if (!axisWord(w[i], a) || !a.known) continue;
                shift_[a.axis] = a.incremental ? shift_[a.axis] + a.value * scale_ : a.value * scale_;
            }
        } else if (cycle == 8 || cycle == 10 || cycle == 11 || cycle == 19 || cycle == 26) {
            warn("transform-cycle", "coordinate transformation cycle " + std::to_string(cycle) +
                                    " (mirror, rotation, scaling, tilting) is not supported; ignored");
        }
    }

    // PLANE: 가공면을 기울이면 3축 검증의 전제가 깨진다. 각이 모두 0이면 문제없다.
    void plane(const std::vector<std::string>& w) {
        if (w.size() < 2 || w[1] == "RESET") return;
        bool tilted = w[1] != "SPATIAL";
        for (std::size_t i = 2; i < w.size(); ++i) {
            if (w[i].compare(0, 2, "SP") != 0 || w[i].size() < 4) continue;
            double angle = 0.0;
            if (!value(w[i].substr(3), angle) || std::fabs(angle) > 1e-9) tilted = true;
        }
        if (tilted) {
            warn("plane", "tilted working plane (PLANE " + w[1] +
                          ") is not supported; coordinates are used as if the plane were not tilted");
        }
    }

    // 블록의 낱말에서 끝점과 이송, M 기능을 읽는다. L과 C가 함께 쓴다.
    struct Target {
        geom::Vec3 pos;
        bool known[3] = { false, false, false };
        bool rapid = false;
    };
    Target readTarget(const std::vector<std::string>& w, std::size_t first) {
        // M91, M92는 이 블록의 좌표가 기계 좌표라는 뜻이고, M140은 공구 축 방향 후퇴다. 먼저 찾아 둔다.
        bool machine = false, retract = false;
        for (std::size_t i = first; i < w.size(); ++i) {
            if (w[i] == "M91" || w[i] == "M92") machine = true;
            if (w[i] == "M140") retract = true;
        }

        Target t;
        t.pos = pos_;
        std::copy(known_, known_ + 3, t.known);
        for (std::size_t i = first; i < w.size(); ++i) {
            const std::string& word = w[i];
            AxisWord a;
            if (word == "FMAX" || (word == "F" && i + 1 < w.size() && w[i + 1] == "MAX")) {
                t.rapid = true; // "F MAX"처럼 띄어 쓴 것도 받는다
            } else if (word.size() > 1 && word[0] == 'F') {
                double f = 0.0;
                if (value(word.substr(1), f)) feed_ = f; // F500, FQ2 (F AUTO 등은 그대로 둔다)
            } else if (word == "RL" || word == "RR") {
                warn("radius-comp", "tool radius compensation (" + word +
                                    ") is not supported; the programmed path is used as the tool path");
            } else if (axisWord(word, a)) {
                double* p = a.axis == 0 ? &t.pos.x : a.axis == 1 ? &t.pos.y : &t.pos.z;
                if (machine || !a.known) {
                    t.known[a.axis] = false;
                } else if (a.incremental) {
                    if (t.known[a.axis]) *p += a.value * scale_; // 모르는 위치에서의 증분은 여전히 모른다
                } else {
                    *p = a.value * scale_ + shift_[a.axis];
                    t.known[a.axis] = true;
                }
            }
        }
        if (retract) t.known[2] = false;
        return t;
    }

    bool allKnown(const bool known[3]) const { return known[0] && known[1] && known[2]; }

    void addSegment(const geom::Vec3& from, const geom::Vec3& to, bool rapid) {
        if (from == to) return;
        Segment seg;
        seg.start = from;
        seg.end = to;
        seg.type = rapid ? MoveType::Rapid : MoveType::Linear;
        seg.tool = tool_;
        seg.feed = rapid ? 0.0 : feed_;
        seg.line = lineNo_;
        result_.program.segments.push_back(seg);
        if (!label_.empty()) labelsWithMoves_.insert(label_);
    }

    void moveTo(const Target& t) {
        pos_ = t.pos;
        std::copy(t.known, t.known + 3, known_);
    }

    void line(const std::vector<std::string>& w, std::size_t first) {
        const Target t = readTarget(w, first);
        // 세 축을 모두 아는 두 점 사이에서만 구간을 만든다.
        if (allKnown(known_) && allKnown(t.known)) addSegment(pos_, t.pos, t.rapid);
        moveTo(t);
    }

    // CC: 원의 중심. 적은 두 축이 원호의 평면을 정한다. 좌표가 없으면 현재 위치가 중심이다.
    void circleCenter(const std::vector<std::string>& w) {
        bool given[3] = { false, false, false };
        for (std::size_t i = 1; i < w.size(); ++i) {
            AxisWord a;
            if (!axisWord(w[i], a)) continue;
            double* c = a.axis == 0 ? &center_.x : a.axis == 1 ? &center_.y : &center_.z;
            const double current = a.axis == 0 ? pos_.x : a.axis == 1 ? pos_.y : pos_.z;
            given[a.axis] = true;
            if (!a.known || (a.incremental && !known_[a.axis])) {
                centerKnown_[a.axis] = false;
                continue;
            }
            *c = a.incremental ? current + a.value * scale_ : a.value * scale_ + shift_[a.axis];
            centerKnown_[a.axis] = true;
        }
        if (!given[0] && !given[1] && !given[2]) {
            center_ = pos_;
            std::copy(known_, known_ + 3, centerKnown_);
            return;
        }
        // 평면의 두 축 (u, v). DR+는 u에서 v 쪽으로 도는 방향이다: XY, ZX, YZ.
        if (given[0] && given[1]) { planeU_ = 0; planeV_ = 1; }
        else if (given[2] && given[0]) { planeU_ = 2; planeV_ = 0; }
        else if (given[1] && given[2]) { planeU_ = 1; planeV_ = 2; }
    }

    // C: 현재 위치에서 끝점까지, CC를 중심으로 도는 원호. 짧은 직선으로 나눠 넣는다.
    void arc(const std::vector<std::string>& w) {
        for (const std::string& word : w) {
            if (word == "DR+") clockwise_ = false;
            else if (word == "DR-") clockwise_ = true;
        }
        const Target t = readTarget(w, 1);
        const int u = planeU_, v = planeV_, n = 3 - u - v; // n은 평면 밖의 축
        const bool ready = allKnown(known_) && allKnown(t.known) && centerKnown_[u] && centerKnown_[v];
        if (!ready) {
            warn("arc-unknown", "arc with an unknown start point or center; skipped");
            moveTo(t);
            return;
        }

        const auto get = [](const geom::Vec3& p, int axis) { return axis == 0 ? p.x : axis == 1 ? p.y : p.z; };
        const double cu = get(center_, u), cv = get(center_, v);
        const double su = get(pos_, u) - cu, sv = get(pos_, v) - cv;
        const double eu = get(t.pos, u) - cu, ev = get(t.pos, v) - cv;
        const double r0 = std::hypot(su, sv), r1 = std::hypot(eu, ev);
        if (r0 < 1e-9) { // 시작점이 중심이면 원호가 아니다
            addSegment(pos_, t.pos, t.rapid);
            moveTo(t);
            return;
        }

        // 도는 각. 끝점이 시작점과 같으면 한 바퀴다.
        const double a0 = std::atan2(sv, su);
        double sweep = std::atan2(ev, eu) - a0;
        const bool fullCircle = std::hypot(eu - su, ev - sv) < 1e-6;
        if (clockwise_) {
            while (sweep >= 0.0) sweep -= 2.0 * kPi;
            if (fullCircle) sweep = -2.0 * kPi;
        } else {
            while (sweep <= 0.0) sweep += 2.0 * kPi;
            if (fullCircle) sweep = 2.0 * kPi;
        }

        // 현의 오차가 kArcChordTolerance 이하가 되도록 나눈다: 한 조각의 각 = 2 acos(1 - 오차 / 반경)
        const double r = (std::max)(r0, r1);
        const double stepAngle = r > kArcChordTolerance ? 2.0 * std::acos(1.0 - kArcChordTolerance / r) : kPi;
        const int count = std::clamp(static_cast<int>(std::ceil(std::fabs(sweep) / stepAngle)), 1, kMaxArcSegments);

        const double n0 = get(pos_, n), n1 = get(t.pos, n);
        geom::Vec3 from = pos_;
        for (int i = 1; i <= count; ++i) {
            geom::Vec3 to = t.pos; // 마지막 점은 프로그램에 적힌 끝점 그대로
            if (i < count) {
                // 반경과 평면 밖의 축은 시작에서 끝까지 고르게 바뀐다 (끝점의 반경이 조금 달라도 이어지게).
                const double f = static_cast<double>(i) / count;
                const double a = a0 + sweep * f, radius = r0 + (r1 - r0) * f;
                double xyz[3];
                xyz[u] = cu + radius * std::cos(a);
                xyz[v] = cv + radius * std::sin(a);
                xyz[n] = n0 + (n1 - n0) * f;
                to = geom::Vec3(xyz[0], xyz[1], xyz[2]);
            }
            addSegment(from, to, t.rapid);
            from = to;
        }
        moveTo(t);
    }

    NcParseResult result_;
    std::uint32_t lineNo_ = 0;       // 파일의 실제 줄 번호 (블록 번호가 아니다)
    std::set<std::string> warned_;

    geom::Vec3 pos_;                 // 현재 위치 (mm, 데이텀 이동을 더한 값)
    bool known_[3] = { false, false, false }; // 축마다 현재 위치를 아는지
    double shift_[3] = { 0.0, 0.0, 0.0 };     // 데이텀 이동 (mm)
    double scale_ = 1.0;             // INCH 프로그램이면 25.4
    double feed_ = 0.0;
    int tool_ = 0;
    std::map<int, double> q_;        // 값을 아는 Q 파라미터

    geom::Vec3 center_;              // CC로 정한 원의 중심
    bool centerKnown_[3] = { false, false, false };
    int planeU_ = 0, planeV_ = 1;    // 원호 평면의 두 축
    bool clockwise_ = false;         // 마지막 DR (DR-이면 true)

    std::string label_;              // 지금 읽고 있는 레이블 (LBL n ~ LBL 0 사이). 밖이면 비어 있다
    std::set<std::string> labelsWithMoves_;
};

} // namespace

bool isHeidenhain(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const std::vector<std::string> words = splitBlock(line);
        if (words.empty()) continue;
        return words.size() >= 2 && words[0] == "BEGIN" && words[1] == "PGM";
    }
    return false;
}

NcParseResult parseHeidenhain(const std::string& text, const util::Progress& progress) {
    NcParseResult result = Parser().run(text, progress);
    result.format = NcFormat::Heidenhain;
    return result;
}

} // namespace dure::nc
