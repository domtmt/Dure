#pragma once

#include <filesystem>

#include "geom/Mesh.h"

namespace dure::io {

// STL 파일을 읽는다. ASCII와 Binary를 자동 판별한다.
// 파일을 열 수 없거나 삼각형이 없으면 std::runtime_error를 던진다.
geom::Mesh readStl(const std::filesystem::path& path);

} // namespace dure::io
