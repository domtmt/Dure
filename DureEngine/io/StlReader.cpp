#include "io/StlReader.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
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

// 진행률에서 파일 읽기가 차지하는 몫. 나머지는 읽은 내용을 삼각형으로 바꾸는 일이다.
// 큰 파일은 디스크에서 읽는 시간이 대부분이라 읽기 쪽을 크게 잡았다 (어림값).
constexpr double kReadShare = 0.7;
constexpr std::size_t kReadChunk = std::size_t{ 4 } << 20;   // 한 번에 읽는 크기 (4 MB)
constexpr std::uint32_t kReportTriangles = 1u << 16;         // 이만큼의 삼각형마다 진행 상황을 알린다

// 파일 내용을 통째로 읽는다. 조각마다 진행 상황(0 ~ kReadShare)을 알린다.
std::vector<char> readAll(std::ifstream& file, std::uintmax_t size, const util::Progress& progress) {
    std::vector<char> data(static_cast<std::size_t>(size));
    std::size_t done = 0;
    while (done < data.size()) {
        const std::size_t want = (std::min)(kReadChunk, data.size() - done);
        file.read(data.data() + done, static_cast<std::streamsize>(want));
        const std::size_t got = static_cast<std::size_t>(file.gcount());
        if (got == 0) break; // 읽는 사이에 파일이 줄었다
        done += got;
        util::report(progress, kReadShare * static_cast<double>(done) / static_cast<double>(data.size()));
    }
    data.resize(done);
    return data;
}

geom::Mesh parseBinary(const std::vector<char>& data, const util::Progress& progress) {
    geom::Mesh mesh;
    const std::uint32_t count = readU32(data.data() + 80);
    mesh.triangles.reserve(count);
    const char* p = data.data() + kBinaryHeaderSize;
    for (std::uint32_t i = 0; i < count; ++i, p += kBinaryTriangleSize) {
        if (i % kReportTriangles == 0) {
            util::report(progress, kReadShare + (1.0 - kReadShare) * i / count);
        }
        geom::Triangle t;
        for (int k = 0; k < 3; ++k) {
            const char* q = p + 12 + 12 * k; // 법선 12바이트를 건너뜀
            t.v[k] = geom::Vec3(readF32(q), readF32(q + 4), readF32(q + 8));
        }
        mesh.triangles.push_back(t);
    }
    return mesh;
}

geom::Mesh parseAscii(const std::vector<char>& data, const util::Progress& progress) {
    geom::Mesh mesh;
    std::istringstream in(std::string(data.begin(), data.end()));
    const double size = static_cast<double>((std::max)(data.size(), std::size_t{ 1 }));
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
            // 읽은 위치로 진행 상황을 알린다.
            if (progress && mesh.triangles.size() % 4096 == 0) {
                const double at = static_cast<double>(in.tellg());
                if (at >= 0.0) util::report(progress, kReadShare + (1.0 - kReadShare) * (std::min)(at / size, 1.0));
            }
        }
    }
    return mesh;
}

} // namespace

geom::Mesh readStl(const std::filesystem::path& path, const util::Progress& progress) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("STL: cannot open file: " + path.string());
    }
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) throw std::runtime_error("STL: cannot open file: " + path.string());
    util::report(progress, 0.0);
    const std::vector<char> data = readAll(file, size, progress);

    geom::Mesh mesh = isBinary(data) ? parseBinary(data, progress) : parseAscii(data, progress);
    util::report(progress, 1.0);
    if (mesh.triangles.empty()) {
        throw std::runtime_error("STL: no triangles in file: " + path.string());
    }
    return mesh;
}

} // namespace dure::io
