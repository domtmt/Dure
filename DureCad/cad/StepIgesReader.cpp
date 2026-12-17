#include "cad/StepIgesReader.h"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <istream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

// OpenCASCADE(OCCT) 헤더는 이 파일에서만 쓴다. 다른 프로젝트는 OCCT를 알 필요가 없다.
#pragma warning(push, 0)
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <BinTools.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <IGESControl_Reader.hxx>
#include <IMeshTools_Parameters.hxx>
#include <Message.hxx>
#include <Message_Messenger.hxx>
#include <Message_PrinterOStream.hxx>
#include <Message_ProgressIndicator.hxx>
#include <Message_ProgressRange.hxx>
#include <Message_ProgressScope.hxx>
#include <Poly_Triangulation.hxx>
#include <STEPControl_Reader.hxx>
#include <Standard_Failure.hxx>
#include <Standard_Version.hxx>
#include <TopAbs_Orientation.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#pragma warning(pop)

namespace dure::cad {

// SurfaceShape가 가리키는 실제 내용
struct SurfaceShape::Impl {
    TopoDS_Shape shape;
    std::string format; // "STEP" 또는 "IGES" (오류 메시지용)
    std::string source; // 파일 경로 (오류 메시지용)
};

namespace {

// IGES 면을 봉합할 때 같은 변으로 보는 거리 (mm)
constexpr double kSewTolerance = 0.01;

// 읽기 안에서 단계별로 차지하는 몫 (합계 100). 실제 걸리는 시간은 파일마다 달라서 어림값이다.
struct LoadWeights {
    double read, convert, sew;
};
constexpr LoadWeights kStepWeights{ 30.0, 70.0, 0.0 };
constexpr LoadWeights kIgesWeights{ 20.0, 55.0, 25.0 };

// 삼각형 만들기 안에서의 몫 (합계 100)
constexpr double kTessellateWeight = 90.0;
constexpr double kCollectWeight = 10.0;

// 읽기와 삼각형 만들기를 한 번에 할 때(readStep, readIges) 읽기가 전체에서 차지하는 비율
constexpr double kLoadShare = 0.5;

// 저장 파일의 첫 줄. 저장 방식이나 읽는 과정(보정, 봉합 거리 등)을 바꾸면 숫자를 올려 옛 파일을 버리게 한다.
// OCCT 버전도 함께 적는다. 버전이 다르면 변환 결과가 달라질 수 있기 때문이다.
const std::string kSavedShapeMagic = std::string("DURE-SHAPE 1 OCCT ") + OCC_VERSION_COMPLETE;

// OCCT는 파일 경로를 UTF-8 문자열로 받는다. 한글 경로도 이 형식이면 열린다.
std::string toUtf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(u8.begin(), u8.end());
}

// OCCT가 변환 과정을 콘솔에 출력하지 않도록 한다. 우리 프로그램의 출력과 섞이는 것을 막는다.
void silenceOcctMessages() {
    Message::DefaultMessenger()->RemovePrinters(STANDARD_TYPE(Message_PrinterOStream));
}

// OCCT가 알려 주는 진행률을 우리 ProgressCallback으로 전달한다.
// OCCT는 진행률이 바뀔 때 Show를, 계속해도 되는지 물을 때 UserBreak를 부른다.
class ProgressRelay : public Message_ProgressIndicator {
public:
    ProgressRelay(const ProgressCallback& callback, LoadStage first) : callback_(callback), stage_(first) {}

    // 새 단계에 들어갔음을 알린다. known이 false이면 중간 진행률을 알 수 없는 단계다.
    void setStage(LoadStage stage, bool known = true) {
        stage_ = stage;
        known_ = known;
        report(GetPosition());
    }

    // 진행 상황을 알리고, 그만두라는 답(false)을 받으면 기억해 둔다.
    void report(double fraction) {
        if (callback_ && !callback_(LoadProgress{ stage_.load(), fraction, known_.load() })) canceled_ = true;
    }

    // 그만두라는 요청을 받았으면 예외를 던진다. 단계가 끝날 때마다 부른다.
    void throwIfCanceled() const {
        if (canceled_) throw LoadCanceled();
    }

    bool UserBreak() override { return canceled_; }
    void Show(const Message_ProgressScope&, const bool) override { report(GetPosition()); }

private:
    const ProgressCallback& callback_;
    std::atomic<LoadStage> stage_;
    std::atomic<bool> known_{ true };
    std::atomic<bool> canceled_{ false };
};

// 파일을 조각 단위로 읽으면서, 읽은 위치를 진행 상황으로 알리는 스트림 버퍼.
// OCCT가 저장해 둔 형상을 읽는 동안(BinTools::Read) 얼마나 읽었는지 알려 주기 위한 것이다.
// OCCT가 파일 안에서 위치를 옮기는 경우에 대비해 위치 이동(seek)도 받는다.
class ProgressFileBuf : public std::streambuf {
public:
    // file은 읽기 시작할 위치에 있어야 한다. size는 파일 전체 크기.
    ProgressFileBuf(std::ifstream& file, std::uintmax_t size, const ProgressCallback& progress)
        : file_(file), size_(static_cast<off_type>(size)), progress_(progress), buffer_(kChunk),
          base_(static_cast<off_type>(file.tellg())) {
        setg(buffer_.data(), buffer_.data(), buffer_.data());
    }

    // 진행 상황 함수가 그만두라고 했는가. 그 뒤로는 파일 끝에 닿은 것처럼 읽기가 실패한다.
    bool canceled() const { return canceled_; }

protected:
    int_type underflow() override {
        if (gptr() < egptr()) return traits_type::to_int_type(*gptr());
        if (canceled_) return traits_type::eof();
        base_ += egptr() - eback(); // 다음 조각이 시작되는 파일 위치
        file_.read(buffer_.data(), static_cast<std::streamsize>(buffer_.size()));
        const std::streamsize got = file_.gcount();
        setg(buffer_.data(), buffer_.data(), buffer_.data() + (std::max)(got, std::streamsize{ 0 }));
        if (got <= 0) return traits_type::eof();
        if (progress_ && size_ > 0) {
            const double fraction = static_cast<double>(base_ + got) / static_cast<double>(size_);
            if (!progress_(LoadProgress{ LoadStage::ReadFile, (std::min)(fraction, 1.0) })) {
                canceled_ = true;
                return traits_type::eof();
            }
        }
        return traits_type::to_int_type(*gptr());
    }

    pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode) override {
        const off_type current = base_ + (gptr() - eback());
        if (dir == std::ios_base::beg) return seekTo(off);
        if (dir == std::ios_base::cur) return off == 0 ? pos_type(current) : seekTo(current + off);
        return seekTo(size_ + off);
    }
    pos_type seekpos(pos_type pos, std::ios_base::openmode) override { return seekTo(off_type(pos)); }

private:
    static constexpr std::size_t kChunk = std::size_t{ 1 } << 20; // 한 번에 읽는 크기 (1 MB)

    pos_type seekTo(off_type target) {
        if (target < 0 || target > size_) return pos_type(off_type(-1));
        const off_type end = base_ + (egptr() - eback());
        if (target >= base_ && target <= end) {
            // 지금 들고 있는 조각 안이면 읽는 위치만 옮긴다.
            setg(eback(), eback() + (target - base_), egptr());
        } else {
            file_.clear();
            file_.seekg(target);
            base_ = target;
            setg(buffer_.data(), buffer_.data(), buffer_.data());
        }
        return pos_type(target);
    }

    std::ifstream& file_;
    off_type size_;
    const ProgressCallback& progress_;
    std::vector<char> buffer_;
    off_type base_;          // buffer_의 첫 바이트가 파일의 몇째 바이트인가
    bool canceled_ = false;
};

// OCCT 예외(Standard_Failure)를 std::runtime_error로 바꾼다.
[[noreturn]] void rethrow(const Standard_Failure& failure, const std::string& format,
                          const std::string& source) {
    const char* detail = failure.what();
    throw std::runtime_error(format + ": failed to convert file: " + source +
                             (detail && *detail ? std::string(" (") + detail + ")" : std::string()));
}

// 파일 읽기 → 형상 변환 → (IGES만) 봉합. STEP, IGES 리더는 사용법이 같으므로 한 함수로 처리한다.
template <typename Reader>
SurfaceShape load(Reader& reader, const char* format, const LoadWeights& weights,
                  const std::filesystem::path& path, const ProgressCallback& progress) {
    silenceOcctMessages();
    const std::string source = path.string();
    try {
        // whole은 이 함수의 전체 작업(100)이고, Next(몫)으로 단계마다 구간을 떼어 OCCT 함수에 넘긴다.
        // OCCT 함수는 받은 구간 안에서 진행률을 올리고, relay가 그것을 progress로 전달한다.
        const Handle(ProgressRelay) relay = new ProgressRelay(progress, LoadStage::ReadFile);
        Message_ProgressScope whole(relay->Start(), nullptr, 100.0);

        relay->setStage(LoadStage::ReadFile, false);
        {
            // 파일 해석은 진행률을 알려 주지 않는다. 끝나면 구간이 닫히면서 몫만큼 한 번에 올라간다.
            // (그래서 이 단계는 "진행률을 알 수 없음"으로 알린다.)
            const Message_ProgressRange range = whole.Next(weights.read);
            if (reader.ReadFile(toUtf8(path).c_str()) != IFSelect_RetDone) {
                throw std::runtime_error(std::string(format) + ": cannot read file: " + source);
            }
        }
        relay->throwIfCanceled();

        relay->setStage(LoadStage::Convert);
        reader.TransferRoots(whole.Next(weights.convert)); // 파일 안의 모든 최상위 형상을 변환한다
        relay->throwIfCanceled();
        TopoDS_Shape shape = reader.OneShape();            // 여러 개이면 하나의 묶음으로 돌려준다
        if (shape.IsNull()) {
            throw std::runtime_error(std::string(format) + ": no shape in file: " + source);
        }

        if (weights.sew > 0.0) {
            // IGES는 면이 서로 이어지지 않은 채로 들어오는 경우가 많다.
            // 가까운 변을 하나로 합쳐 두면 이웃한 면의 삼각형이 경계에서 맞물린다.
            relay->setStage(LoadStage::Sew);
            BRepBuilderAPI_Sewing sewing(kSewTolerance);
            sewing.Add(shape);
            sewing.Perform(whole.Next(weights.sew));
            relay->throwIfCanceled();
            if (!sewing.SewedShape().IsNull()) shape = sewing.SewedShape();
        }
        relay->report(1.0);
        relay->throwIfCanceled();

        SurfaceShape result;
        result.impl = std::make_shared<SurfaceShape::Impl>();
        result.impl->shape = shape;
        result.impl->format = format;
        result.impl->source = source;
        return result;
    } catch (const Standard_Failure& failure) {
        rethrow(failure, format, source);
    }
}

// 형상의 모든 면에 붙어 있는 삼각형을 Mesh에 모은다.
geom::Mesh collectTriangles(const TopoDS_Shape& shape) {
    // 먼저 전체 삼각형 수를 세어 자리를 한 번만 잡는다.
    // (면마다 자리를 다시 잡으면 면이 수만 개인 금형에서 복사가 반복되어 매우 느려진다.)
    std::size_t total = 0;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        TopLoc_Location location;
        const Handle(Poly_Triangulation) tri =
            BRep_Tool::Triangulation(TopoDS::Face(it.Current()), location);
        if (!tri.IsNull()) total += static_cast<std::size_t>(tri->NbTriangles());
    }

    geom::Mesh mesh;
    mesh.triangles.reserve(total);
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        const TopoDS_Face& face = TopoDS::Face(it.Current());
        TopLoc_Location location;
        const Handle(Poly_Triangulation) tri = BRep_Tool::Triangulation(face, location);
        if (tri.IsNull()) continue; // 삼각형으로 나누지 못한 면은 건너뛴다

        // 삼각형의 꼭짓점은 면의 자체 좌표로 들어 있으므로 면의 위치 변환을 곱한다.
        const gp_Trsf transform = location.Transformation();
        // 뒤집힌 면은 꼭짓점 순서를 바꿔 바깥쪽이 앞면이 되게 한다.
        const bool reversed = face.Orientation() == TopAbs_REVERSED;

        for (int i = 1; i <= tri->NbTriangles(); ++i) { // OCCT의 번호는 1부터
            int n[3];
            tri->Triangle(i).Get(n[0], n[1], n[2]);
            if (reversed) std::swap(n[1], n[2]);
            geom::Triangle t;
            for (int k = 0; k < 3; ++k) {
                const gp_Pnt p = tri->Node(n[k]).Transformed(transform);
                t.v[k] = geom::Vec3(p.X(), p.Y(), p.Z());
            }
            mesh.triangles.push_back(t);
        }
    }
    return mesh;
}

// 진행률 0~1을 [begin, end] 구간으로 옮겨 전달하는 함수를 만든다. progress가 비어 있으면 빈 함수.
ProgressCallback scaled(const ProgressCallback& progress, double begin, double end) {
    if (!progress) return {};
    return [&progress, begin, end](const LoadProgress& p) {
        return progress(LoadProgress{ p.stage, begin + (end - begin) * p.fraction });
    };
}

} // namespace

SurfaceShape loadStep(const std::filesystem::path& path, const ProgressCallback& progress) {
    STEPControl_Reader reader;
    return load(reader, "STEP", kStepWeights, path, progress);
}

SurfaceShape loadIges(const std::filesystem::path& path, const ProgressCallback& progress) {
    IGESControl_Reader reader;
    return load(reader, "IGES", kIgesWeights, path, progress);
}

bool saveShape(const SurfaceShape& surface, const std::filesystem::path& file, const std::string& tag) {
    if (surface.empty()) return false;
    try {
        // 쓰는 도중에 프로그램이 끝나도 반쯤 쓴 파일이 남지 않도록, 임시 이름으로 쓴 뒤 이름을 바꾼다.
        std::filesystem::path temp = file;
        temp += ".tmp";
        {
            std::ofstream out(temp, std::ios::binary);
            if (!out) return false;
            // 첫 세 줄은 글자(식별용)이고, 그 뒤가 OCCT 이진 형상이다.
            out << kSavedShapeMagic << "\n" << tag << "\n" << surface.impl->format << "\n";
            BinTools::Write(surface.impl->shape, out, false, false, BinTools_FormatVersion_CURRENT);
            out.flush();
            if (!out) return false;
        }
        std::filesystem::rename(temp, file);
        return true;
    } catch (...) {
        return false; // 저장은 속도를 위한 것이므로 실패해도 읽기는 계속한다
    }
}

SurfaceShape loadSavedShape(const std::filesystem::path& file, const std::string& tag,
                            const std::filesystem::path& source, const ProgressCallback& progress) {
    try {
        std::ifstream in(file, std::ios::binary);
        if (!in) return {};
        std::string magic, savedTag, format;
        std::getline(in, magic);
        std::getline(in, savedTag);
        std::getline(in, format);
        if (!in || magic != kSavedShapeMagic || savedTag != tag) return {};

        silenceOcctMessages();
        TopoDS_Shape shape;
        if (progress) {
            // 읽은 양을 진행 상황으로 알리는 버퍼를 사이에 끼운다.
            std::error_code ec;
            const std::uintmax_t size = std::filesystem::file_size(file, ec);
            if (ec) return {};
            ProgressFileBuf buffer(in, size, progress);
            std::istream stream(&buffer);
            BinTools::Read(shape, stream);
            if (buffer.canceled()) throw LoadCanceled();
        } else {
            BinTools::Read(shape, in);
        }
        if (shape.IsNull()) return {};

        SurfaceShape result;
        result.impl = std::make_shared<SurfaceShape::Impl>();
        result.impl->shape = shape;
        result.impl->format = format;
        result.impl->source = source.string();
        return result;
    } catch (const LoadCanceled&) {
        throw;
    } catch (...) {
        return {}; // 읽지 못하면 원본 파일을 다시 변환하면 된다
    }
}

std::string tessellatorVersion() {
    return std::string("OCCT ") + OCC_VERSION_COMPLETE;
}

geom::Mesh tessellate(const SurfaceShape& surface, const TessellationOptions& options,
                      const ProgressCallback& progress) {
    if (surface.empty()) throw std::runtime_error("design: no shape to tessellate");
    silenceOcctMessages();
    const SurfaceShape::Impl& impl = *surface.impl;
    try {
        const Handle(ProgressRelay) relay = new ProgressRelay(progress, LoadStage::Tessellate);
        Message_ProgressScope whole(relay->Start(), nullptr, 100.0);

        relay->setStage(LoadStage::Tessellate);
        // 앞서 다른 오차로 만든 삼각형이 면에 붙어 있으면 지운다. 항상 요청한 오차로 새로 나눈다.
        BRepTools::Clean(impl.shape);
        IMeshTools_Parameters params;
        params.Deflection = options.chordTolerance; // 절대 거리 (mm)
        params.Angle = options.angleTolerance;
        params.Relative = false;
        params.InParallel = true; // 면을 여러 스레드에서 나눈다
        // 만들면서 바로 실행한다. 결과 삼각형은 각 면에 붙어 저장된다.
        BRepMesh_IncrementalMesh mesher(impl.shape, params, whole.Next(kTessellateWeight));
        relay->throwIfCanceled();

        relay->setStage(LoadStage::Collect);
        geom::Mesh mesh = collectTriangles(impl.shape);
        BRepTools::Clean(impl.shape); // Mesh로 옮겼으므로 면에 붙은 사본은 지워 메모리를 돌려준다
        if (mesh.triangles.empty()) {
            throw std::runtime_error(impl.format + ": no surfaces in file: " + impl.source);
        }
        relay->report(1.0);
        relay->throwIfCanceled();
        return mesh;
    } catch (const Standard_Failure& failure) {
        rethrow(failure, impl.format, impl.source);
    }
}

geom::Mesh readStep(const std::filesystem::path& path, const TessellationOptions& options,
                    const ProgressCallback& progress) {
    const SurfaceShape shape = loadStep(path, scaled(progress, 0.0, kLoadShare));
    return tessellate(shape, options, scaled(progress, kLoadShare, 1.0));
}

geom::Mesh readIges(const std::filesystem::path& path, const TessellationOptions& options,
                    const ProgressCallback& progress) {
    const SurfaceShape shape = loadIges(path, scaled(progress, 0.0, kLoadShare));
    return tessellate(shape, options, scaled(progress, kLoadShare, 1.0));
}

} // namespace dure::cad
