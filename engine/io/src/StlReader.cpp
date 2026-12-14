#include "dure/io/StlReader.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace dure::io {
namespace {

constexpr std::size_t kHeaderSize = 80;
constexpr std::size_t kTriangleSize = 50;  // float 12개 + 속성 2바이트

// Binary STL은 파일 크기가 84 + 50 * 삼각형 수와 정확히 일치함.
// "solid"로 시작하는 Binary 파일이 있으므로 머리말 대신 크기로 판별.
bool isBinary(const std::vector<char>& data) {
    if (data.size() < kHeaderSize + 4) return false;
    std::uint32_t count = 0;
    std::memcpy(&count, data.data() + kHeaderSize, 4);
    return data.size() == kHeaderSize + 4 + static_cast<std::size_t>(count) * kTriangleSize;
}

geom::Mesh parseBinary(const std::vector<char>& data) {
    std::uint32_t count = 0;
    std::memcpy(&count, data.data() + kHeaderSize, 4);

    geom::Mesh mesh;
    mesh.triangles.reserve(count);
    const char* p = data.data() + kHeaderSize + 4;
    for (std::uint32_t i = 0; i < count; ++i, p += kTriangleSize) {
        float f[12];
        std::memcpy(f, p, sizeof(f));  // f[0..2]는 법선, 사용하지 않음
        geom::Triangle t;
        for (int k = 0; k < 3; ++k) {
            t.v[k] = {f[3 + k * 3], f[4 + k * 3], f[5 + k * 3]};
        }
        mesh.triangles.push_back(t);
    }
    return mesh;
}

geom::Mesh parseAscii(const std::vector<char>& data) {
    std::istringstream in(std::string(data.begin(), data.end()));
    geom::Mesh mesh;
    geom::Triangle t;
    int n = 0;
    std::string word;
    while (in >> word) {
        if (word != "vertex") continue;
        double x = 0, y = 0, z = 0;
        if (!(in >> x >> y >> z)) throw std::runtime_error("STL: vertex 좌표 해석 실패");
        t.v[n++] = {x, y, z};
        if (n == 3) {
            mesh.triangles.push_back(t);
            n = 0;
        }
    }
    if (n != 0) throw std::runtime_error("STL: 삼각형을 이루지 못한 vertex 존재");
    return mesh;
}

}  // namespace

geom::Mesh readStl(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("STL: 파일 열기 실패: " + path.string());

    std::vector<char> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    geom::Mesh mesh = isBinary(data) ? parseBinary(data) : parseAscii(data);
    if (mesh.triangles.empty()) throw std::runtime_error("STL: 삼각형 없음: " + path.string());
    return mesh;
}

}  // namespace dure::io
