#pragma once

#include <cstdint>
#include <vector>

#include "geom/Aabb.h"
#include "geom/Mesh.h"
#include "gfx/Renderer.h"
#include "nc/NcProgram.h"
#include "verify/Deviation.h"
#include "zmap/ZMap.h"

namespace dure::viewer {

// 화면에 그릴 형상 하나 (정점과 인덱스)
struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices; // 비어 있으면 정점 순서대로
};

// 설계 형상: 회색 삼각형. 위치가 같은 꼭짓점은 정점 하나로 합치고 삼각형은 인덱스로 가리킨다
// (보통 정점 수가 삼각형 수의 절반쯤이 되어, 삼각형마다 정점 3개를 둘 때보다 GPU 메모리가 1/4쯤으로 준다).
// 정점을 함께 쓰므로 법선은 넣지 않는다. Renderer::createMesh에 faceNormals = true로 올려야 한다.
MeshData buildDesignMesh(const geom::Mesh& mesh, const util::Progress& progress = {});

// 툴패스: NC 프로그램의 구간을 선으로 만든다 (공구 끝점이 지나는 길).
// 가공 이송(절삭)은 cutColor, 급속 이송은 rapidColor로 칠한다.
MeshData buildToolpath(const nc::NcProgram& program, const float cutColor[4], const float rapidColor[4]);

// 편차 색 (ResultView와 범례가 함께 쓴다). maxExcess, maxGouge는 양수 크기.
//   공차 이내 = 녹색, 미삭(+) = 파랑, 과삭(-) = 빨강. 편차가 클수록 진하다.
//   미절삭(공구가 지나지 않은 곳)과 설계가 없는 곳 = 회색.
void deviationColor(double deviation, verify::CellClass cls, double maxExcess, double maxGouge,
                    float outColor[4]);

// 편차 색 지도: 설계 형상 위에 편차 색을 직접 입힐 때 쓴다 (Renderer::setColorMap).
// 단계 0은 격자의 칸마다 편차 색 하나이고, 설계 형상이 덮지 않는 칸은 비워 둔다(알파 0).
// 그 위 단계는 2 x 2칸씩 묶어 그중 가장 나쁜 칸의 색을 넣는다 (나쁜 순서: 과삭 > 미삭 > 공차 이내 > 값 없음,
// 분류가 같으면 편차가 큰 쪽). 그래서 축소해 봐도 작은 과삭이 사라지지 않는다.
// maxSize는 텍스처 한 변의 최대 칸 수다. 격자가 그보다 크면 묶은 단계부터 시작한다.
ColorMap buildDeviationColorMap(const verify::DeviationMap& dev, const zmap::ZMap& cut, double maxExcess,
                                double maxGouge, int maxSize);

} // namespace dure::viewer
