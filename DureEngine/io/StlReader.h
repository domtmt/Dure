#pragma once

#include <filesystem>

#include "geom/Mesh.h"
#include "util/Progress.h"

namespace dure::io {

// STL 파일을 읽는다. ASCII와 Binary를 자동 판별한다.
// 파일을 열 수 없거나 삼각형이 없으면 std::runtime_error를 던진다.
// progress를 주면 읽은 양에 따라 진행 상황을 알린다 (util/Progress.h).
geom::Mesh readStl(const std::filesystem::path& path, const util::Progress& progress = {});

} // namespace dure::io
