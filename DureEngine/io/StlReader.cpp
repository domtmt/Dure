#include "io/StlReader.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace dure::io {

namespace {

constexpr std::size_t kBinaryHeaderSize = 84; // 머리말 80바이트 + 삼각형 수 4바이트
constexpr std::size_t kBinaryTriangleSize = 50; // 법선 12 + 꼭짓점 36 + 속성 2

// Binary STL은 little-endian이다. 대상 플랫폼(x64)도 little-endian이므로 그대로 복사한다.
std::uint32_t readU32(const char* p) {
    std::uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

float readF32(const char* p) {
    float v = 0.0f;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

// 파일 크기가 84 + 50 * 삼각형 수와 일치하면 Binary로 본다.
// "solid"로 시작하는 Binary 파일이 있으므로 머리말로는 판별하지 않는다.
bool isBinary(const std::vector<char>& data) {
    if (data.size() < kBinaryHeaderSize) return false;
    const std::uint64_t count = readU32(data.data() + 80);
    return kBinaryHeaderSize + kBinaryTriangleSize * count == data.size();
}

geom::Mesh parseBinary(const std::vector<char>& data) {
    geom::Mesh mesh;
    const std::uint32_t count = readU32(data.data() + 80);
    mesh.triangles.reserve(count);
    const char* p = data.data() + kBinaryHeaderSize;
    for (std::uint32_t i = 0; i < count; ++i, p += kBinaryTriangleSize) {
        geom::Triangle t;
        for (int k = 0; k < 3; ++k) {
            const char* q = p + 12 + 12 * k; // 법선 12바이트를 건너뜀
            t.v[k] = geom::Vec3(readF32(q), readF32(q + 4), readF32(q + 8));
        }
        mesh.triangles.push_back(t);
    }
    return mesh;
}

geom::Mesh parseAscii(const std::vector<char>& data) {
    geom::Mesh mesh;
    std::istringstream in(std::string(data.begin(), data.end()));
    std::string token;
    geom::Triangle t;
    int filled = 0; // 현재 삼각형에 채운 꼭짓점 수
    while (in >> token) {
        if (token != "vertex") continue;
        double x = 0.0, y = 0.0, z = 0.0;
        if (!(in >> x >> y >> z)) {
            throw std::runtime_error("STL: invalid vertex in ASCII file");
        }
        t.v[filled++] = geom::Vec3(x, y, z);
        if (filled == 3) {
            mesh.triangles.push_back(t);
            filled = 0;
        }
    }
    return mesh;
}

} // namespace

geom::Mesh readStl(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("STL: cannot open file: " + path.string());
    }
    const std::vector<char> data((std::istreambuf_iterator<char>(file)),
                                 std::istreambuf_iterator<char>());

    geom::Mesh mesh = isBinary(data) ? parseBinary(data) : parseAscii(data);
    if (mesh.triangles.empty()) {
        throw std::runtime_error("STL: no triangles in file: " + path.string());
    }
    return mesh;
}

} // namespace dure::io
