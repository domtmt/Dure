#include "cad/DesignReader.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "io/StlReader.h"
#include "zmap/ZMap.h"

namespace dure::cad {

namespace {

// 확장자를 소문자로 돌려준다 (예: ".STP" → ".stp").
std::string lowerExtension(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

// 진행 상황을 알리고, 그만두라는 답을 받으면 예외를 던진다.
void notify(const ProgressCallback& progress, LoadStage stage, double fraction) {
    if (progress && !progress(LoadProgress{ stage, fraction })) throw LoadCanceled();
}

// 설계 파일을 구별하는 문자열: 절대 경로, 크기, 수정 시각. 파일을 고치면 달라지므로 옛 저장 결과는 쓰이지 않는다.
// 알아낼 수 없으면 빈 문자열.
std::string cacheTag(const std::filesystem::path& path) {
    std::error_code ec;
    const std::filesystem::path full = std::filesystem::absolute(path, ec);
    if (ec) return {};
    const std::uintmax_t size = std::filesystem::file_size(full, ec);
    if (ec) return {};
    const auto time = std::filesystem::last_write_time(full, ec);
    if (ec) return {};
    const std::u8string u8 = full.u8string();
    return std::string(u8.begin(), u8.end()) + "|" + std::to_string(size) + "|" +
           std::to_string(time.time_since_epoch().count());
}

// 문자열을 64비트 수로 줄인다 (FNV-1a). 저장 파일의 이름으로 쓴다.
// 서로 다른 설계가 같은 이름이 되더라도, 파일 안에 적힌 tag를 비교하므로 잘못 읽지는 않는다.
std::string hashName(const std::string& text, const char* extension) {
    std::uint64_t h = 14695981039346656037ull;
    for (const char c : text) {
        h ^= static_cast<unsigned char>(c);
        h *= 1099511628211ull;
    }
    char name[32];
    std::snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(h));
    return std::string(name) + extension;
}

// 저장 파일의 확장자: 변환한 곡면 형상, 설계 높이
constexpr const char* kShapeExtension = ".dshape";
constexpr const char* kHeightsExtension = ".dheight";

// 설계 높이 저장 파일의 첫 줄. 저장 방식이나 높이를 만드는 방법을 바꾸면 숫자를 올려 옛 파일을 버리게 한다.
std::string heightsMagic() {
    return "DURE-HEIGHT 1 " + tessellatorVersion();
}

// 설계 높이 저장 파일에서 글자 세 줄(식별용) 뒤에 오는 고정 크기 부분. 그 뒤로 Z값이 cells개 이어진다.
struct HeightsHeader {
    double bounds[6];  // min x, y, z, max x, y, z
    double originX, originY, cell;
    std::int32_t nx, ny;
    std::uint64_t triangles;
    std::uint64_t cells; // nx * ny
};

// 설계 높이를 파일로 저장한다. 저장하지 못하면 false (예외를 던지지 않는다).
bool saveHeights(const DesignHeights& h, const std::filesystem::path& file, const std::string& key) {
    try {
        // 쓰는 도중에 프로그램이 끝나도 반쯤 쓴 파일이 남지 않도록, 임시 이름으로 쓴 뒤 이름을 바꾼다.
        std::filesystem::path temp = file;
        temp += ".tmp";
        {
            std::ofstream out(temp, std::ios::binary);
            if (!out) return false;
            out << heightsMagic() << "\n" << key << "\n";
            HeightsHeader head{};
            const double b[6] = { h.bounds.min.x, h.bounds.min.y, h.bounds.min.z,
                                  h.bounds.max.x, h.bounds.max.y, h.bounds.max.z };
            std::copy(b, b + 6, head.bounds);
            head.originX = h.map.originX;
            head.originY = h.map.originY;
            head.cell = h.map.cell;
            head.nx = h.map.nx;
            head.ny = h.map.ny;
            head.triangles = h.triangles;
            head.cells = h.map.z.size();
            out.write(reinterpret_cast<const char*>(&head), sizeof(head));
            out.write(reinterpret_cast<const char*>(h.map.z.data()),
                      static_cast<std::streamsize>(h.map.z.size() * sizeof(double)));
            out.flush();
            if (!out) return false;
        }
        std::filesystem::rename(temp, file);
        return true;
    } catch (...) {
        return false; // 저장은 속도를 위한 것이므로 실패해도 계산한 높이는 그대로 쓴다
    }
}

// saveHeights로 저장한 파일을 읽는다. 파일이 없거나, key가 다르거나, 내용이 깨졌으면 false.
// progress를 주면 읽은 양에 따라 진행 상황(ReadFile 단계, 0~1)을 알린다.
bool loadSavedHeights(const std::filesystem::path& file, const std::string& key, DesignHeights& h,
                      const ProgressCallback& progress) {
    try {
        std::ifstream in(file, std::ios::binary);
        if (!in) return false;
        std::string magic, savedKey;
        std::getline(in, magic);
        std::getline(in, savedKey);
        if (!in || magic != heightsMagic() || savedKey != key) return false;

        HeightsHeader head{};
        in.read(reinterpret_cast<char*>(&head), sizeof(head));
        if (!in || head.nx <= 0 || head.ny <= 0 || !(head.cell > 0.0)) return false;
        if (head.cells != static_cast<std::uint64_t>(head.nx) * static_cast<std::uint64_t>(head.ny)) return false;
        // 파일 크기가 맞지 않으면(잘린 파일) 큰 메모리를 잡기 전에 그만둔다.
        std::error_code ec;
        const std::uintmax_t expected =
            static_cast<std::uintmax_t>(in.tellg()) + head.cells * sizeof(double);
        if (std::filesystem::file_size(file, ec) != expected || ec) return false;

        DesignHeights out;
        out.map.originX = head.originX;
        out.map.originY = head.originY;
        out.map.cell = head.cell;
        out.map.nx = head.nx;
        out.map.ny = head.ny;
        out.map.z.resize(static_cast<std::size_t>(head.cells));
        // 조각 단위로 읽으면서 진행 상황을 알린다.
        constexpr std::size_t kChunk = std::size_t{ 8 } << 20;
        char* const data = reinterpret_cast<char*>(out.map.z.data());
        const std::size_t bytes = out.map.z.size() * sizeof(double);
        for (std::size_t done = 0; done < bytes;) {
            const std::size_t want = (std::min)(kChunk, bytes - done);
            in.read(data + done, static_cast<std::streamsize>(want));
            if (!in) return false;
            done += want;
            notify(progress, LoadStage::ReadFile, static_cast<double>(done) / static_cast<double>(bytes));
        }
        out.bounds.min = geom::Vec3(head.bounds[0], head.bounds[1], head.bounds[2]);
        out.bounds.max = geom::Vec3(head.bounds[3], head.bounds[4], head.bounds[5]);
        out.triangles = static_cast<std::size_t>(head.triangles);
        out.fromCache = true;
        h = std::move(out);
        return true;
    } catch (const LoadCanceled&) {
        throw;
    } catch (...) {
        return false; // 읽지 못하면 다시 계산하면 된다
    }
}

// 저장한 파일을 최근에 썼다는 표시로 수정 시각을 지금으로 바꾼다 (오래 쓰지 않은 파일부터 지우기 위해).
void touch(const std::filesystem::path& file) {
    std::error_code ec;
    std::filesystem::last_write_time(file, std::filesystem::file_time_type::clock::now(), ec);
}

// 저장 폴더가 한도를 넘으면 오래 쓰지 않은 파일부터 지운다. keep은 방금 쓴 파일이라 지우지 않는다.
void trimCache(const std::filesystem::path& dir, const std::filesystem::path& keep) {
    struct Entry {
        std::filesystem::path path;
        std::filesystem::file_time_type time;
        std::uintmax_t size;
    };
    std::error_code ec;
    std::vector<Entry> entries;
    std::uintmax_t total = 0;
    for (const auto& item : std::filesystem::directory_iterator(dir, ec)) {
        const std::filesystem::path ext = item.path().extension();
        if (ext != kShapeExtension && ext != kHeightsExtension) continue; // 우리가 만든 파일만 건드린다
        std::error_code e1, e2;
        const Entry entry{ item.path(), item.last_write_time(e1), item.file_size(e2) };
        if (e1 || e2) continue;
        total += entry.size;
        entries.push_back(entry);
    }
    std::sort(entries.begin(), entries.end(),
              [](const Entry& a, const Entry& b) { return a.time < b.time; });
    for (const Entry& entry : entries) {
        if (total <= kCacheLimitBytes) break;
        if (entry.path == keep) continue;
        if (std::filesystem::remove(entry.path, ec)) total -= entry.size;
    }
}

} // namespace

std::filesystem::path defaultCacheDir() {
    // 환경 변수는 이 PC의 문자 인코딩으로 온다. 사용자 폴더 이름이 한글이어도 path가 알맞게 바꾼다.
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, "LOCALAPPDATA") != 0 || value == nullptr) return {};
    const std::filesystem::path base(value);
    std::free(value);
    if (base.empty()) return {};
    return base / "Dure" / "cache";
}

DesignModel DesignModel::load(const std::filesystem::path& path, const ProgressCallback& progress,
                              const std::filesystem::path& cacheDir) {
    const std::string ext = lowerExtension(path);
    DesignModel model;
    const bool surfaces = ext == ".stp" || ext == ".step" || ext == ".igs" || ext == ".iges";

    // 저장해 둔 변환 결과가 있으면 그것을 읽고 끝낸다.
    std::filesystem::path cacheFile;
    std::string tag;
    if (surfaces && !cacheDir.empty()) {
        tag = cacheTag(path);
        if (!tag.empty()) {
            cacheFile = cacheDir / hashName(tag, kShapeExtension);
            model.cacheDir_ = cacheDir; // heights가 설계 높이를 저장할 때 쓴다
            model.cacheTag_ = tag;
            notify(progress, LoadStage::ReadFile, 0.0);
            model.surfaces_ = loadSavedShape(cacheFile, tag, path, progress);
            if (!model.surfaces_.empty()) {
                model.fromCache_ = true;
                touch(cacheFile);
                notify(progress, LoadStage::ReadFile, 1.0);
                return model;
            }
        }
    }

    if (ext == ".stl") {
        // 읽은 양에 따라 진행 상황을 알린다. 그만두라는 답을 받으면 notify가 LoadCanceled를 던진다.
        model.mesh_ = std::make_shared<const geom::Mesh>(io::readStl(path, [&progress](double fraction) {
            notify(progress, LoadStage::ReadFile, fraction);
            return true;
        }));
    } else if (ext == ".stp" || ext == ".step") {
        model.surfaces_ = loadStep(path, progress);
    } else if (ext == ".igs" || ext == ".iges") {
        model.surfaces_ = loadIges(path, progress);
    } else {
        throw std::runtime_error(
            "design: unsupported file type (use .stl, .stp, .step, .igs, .iges): " + path.string());
    }

    // 다음에 빨리 열 수 있도록 변환 결과를 저장한다. 실패해도 읽은 형상은 그대로 쓴다.
    if (!cacheFile.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(cacheDir, ec);
        if (saveShape(model.surfaces_, cacheFile, tag)) trimCache(cacheDir, cacheFile);
    }
    return model;
}

geom::Mesh DesignModel::tessellate(const TessellationOptions& options,
                                   const ProgressCallback& progress) const {
    if (mesh_) {
        notify(progress, LoadStage::Collect, 0.0);
        geom::Mesh copy = *mesh_;
        notify(progress, LoadStage::Collect, 1.0);
        return copy;
    }
    if (surfaces_.empty()) throw std::runtime_error("design: no file has been loaded");
    return cad::tessellate(surfaces_, options, progress);
}

DesignHeights DesignModel::heights(double cell, const TessellationOptions& options,
                                   const ProgressCallback& progress) const {
    if (!mesh_ && surfaces_.empty()) throw std::runtime_error("design: no file has been loaded");

    // 저장해 둔 설계 높이가 있으면 그것을 읽고 끝낸다. 같은 설계 파일이라도 격자 간격이나 오차가 다르면
    // 높이가 달라지므로, 그 값들까지 합쳐 구별한다.
    std::filesystem::path cacheFile;
    std::string key;
    if (!cacheTag_.empty()) {
        char params[96];
        std::snprintf(params, sizeof(params), "|cell %.17g|chord %.17g|angle %.17g", cell,
                      options.chordTolerance, options.angleTolerance);
        key = cacheTag_ + params;
        cacheFile = cacheDir_ / hashName(key, kHeightsExtension);
        notify(progress, LoadStage::ReadFile, 0.0);
        DesignHeights saved;
        if (loadSavedHeights(cacheFile, key, saved, progress)) {
            touch(cacheFile);
            notify(progress, LoadStage::Heights, 1.0);
            return saved;
        }
    }

    // 삼각형: STL은 보관해 둔 것을 그대로 쓰고, 곡면 형상은 요청한 오차로 새로 만든다 (전체의 앞 80%).
    geom::Mesh made;
    const geom::Mesh* mesh = mesh_.get();
    if (!mesh) {
        const auto part = [&progress](const LoadProgress& p) {
            return !progress || progress(LoadProgress{ p.stage, 0.8 * p.fraction });
        };
        made = cad::tessellate(surfaces_, options, part);
        mesh = &made;
    }

    // 삼각형을 격자에 투영한다. 삼각형을 새로 만들었으면 전체의 뒤 20%, 아니면(STL) 전체다.
    const double heightsBegin = mesh_ ? 0.0 : 0.8;
    notify(progress, LoadStage::Heights, heightsBegin);
    DesignHeights h;
    h.bounds = mesh->bounds();
    h.triangles = mesh->triangles.size();
    {
        // makeStock으로 격자의 원점과 칸 수를 정한다. 검증할 때 만드는 소재와 같은 격자가 되게 하기 위해서다.
        zmap::ZMap grid = zmap::makeStock(h.bounds, cell, 0.0);
        grid.z = {};    // 격자 정보만 쓰므로 값은 바로 버린다
        grid.line = {};
        h.map = zmap::makeDesignMap(*mesh, grid, [&progress, heightsBegin](double fraction) {
            notify(progress, LoadStage::Heights, heightsBegin + (1.0 - heightsBegin) * fraction);
            return true;
        });
    }
    h.map.line = {}; // 설계 높이에는 NC 줄 번호가 없다. 칸마다 4바이트를 아낀다
    made = geom::Mesh{}; // 삼각형은 더 쓰지 않는다

    // 다음에 빨리 쓸 수 있도록 저장한다. 실패해도 계산한 높이는 그대로 쓴다.
    if (!cacheFile.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(cacheDir_, ec);
        if (saveHeights(h, cacheFile, key)) trimCache(cacheDir_, cacheFile);
    }
    notify(progress, LoadStage::Heights, 1.0);
    return h;
}

geom::Mesh readDesign(const std::filesystem::path& path, const TessellationOptions& options,
                      const ProgressCallback& progress) {
    // 읽기를 전체의 앞 절반, 삼각형 만들기를 뒤 절반으로 본다.
    const auto part = [&progress](double begin, double end) -> ProgressCallback {
        if (!progress) return {};
        return [&progress, begin, end](const LoadProgress& p) {
            return progress(LoadProgress{ p.stage, begin + (end - begin) * p.fraction });
        };
    };
    const DesignModel model = DesignModel::load(path, part(0.0, 0.5));
    return model.tessellate(options, part(0.5, 1.0));
}

} // namespace dure::cad
