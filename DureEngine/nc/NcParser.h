#pragma once

#include <filesystem>
#include <istream>
#include <string>
#include <vector>

#include "nc/NcProgram.h"

namespace dure::nc {

// NC 해석 결과
struct NcParseResult {
    NcProgram program;
    std::vector<std::string> warnings;
};

// NC 코드를 해석한다. 지원 지령: G00, G01, G90, G91, X Y Z, F, T.
// G02, G03은 끝점까지의 직선으로 대체하고 경고를 한 번만 남긴다.
NcParseResult parseNc(std::istream& in);

// 파일에서 읽어 해석한다. 파일을 열 수 없으면 std::runtime_error를 던진다.
NcParseResult parseNcFile(const std::filesystem::path& path);

} // namespace dure::nc
