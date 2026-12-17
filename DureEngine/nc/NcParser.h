#pragma once

#include <filesystem>
#include <istream>
#include <string>
#include <vector>

#include "nc/NcProgram.h"
#include "util/Progress.h"

namespace dure::nc {

// NC 프로그램의 형식
enum class NcFormat {
    Iso,        // ISO G코드 (G00, G01 ...)
    Heidenhain, // 하이덴하인 대화형 (L, CC, C ...). 보통 확장자가 .h인 파일
};

// NC 해석 결과
struct NcParseResult {
    NcProgram program;
    std::vector<std::string> warnings;
    NcFormat format = NcFormat::Iso;
};

// NC 코드를 해석한다. 형식은 내용을 보고 정한다 (확장자는 보지 않는다):
// 첫 블록이 "BEGIN PGM"이면 하이덴하인 대화형(nc/HeidenhainParser.h), 아니면 ISO G코드다.
//
// ISO에서 지원하는 지령: G00, G01, G90, G91, X Y Z, F, T.
// G02, G03은 끝점까지의 직선으로 대체하고 경고를 한 번만 남긴다.
NcParseResult parseNc(std::istream& in);

// 이미 읽어 둔 내용을 해석한다. progress를 주면 해석한 양에 따라 진행 상황을 알린다 (util/Progress.h).
NcParseResult parseNcText(const std::string& text, const util::Progress& progress = {});

// 파일에서 읽어 해석한다. 파일을 열 수 없으면 std::runtime_error를 던진다.
NcParseResult parseNcFile(const std::filesystem::path& path);

} // namespace dure::nc
