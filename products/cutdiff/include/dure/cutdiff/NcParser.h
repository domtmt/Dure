#pragma once

#include <filesystem>
#include <iosfwd>

#include "dure/cutdiff/NcProgram.h"

namespace dure::cutdiff {

// NC 코드를 직선 구간 목록으로 변환.
// 지원: G00, G01, G90, G91, X Y Z, F, T, 괄호와 세미콜론 주석.
// G02, G03은 끝점까지의 직선으로 대체하고 warnings에 기록.
NcParseResult parseNc(std::istream& in);

// 파일 열기 실패 시 std::runtime_error 발생.
NcParseResult parseNcFile(const std::filesystem::path& path);

}  // namespace dure::cutdiff
