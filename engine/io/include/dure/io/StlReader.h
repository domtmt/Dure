#pragma once

#include <filesystem>

#include "dure/geom/Mesh.h"

namespace dure::io {

// STL 파일(ASCII 또는 Binary)을 읽어 Mesh로 반환.
// 실패 시 std::runtime_error 발생.
geom::Mesh readStl(const std::filesystem::path& path);

}  // namespace dure::io
