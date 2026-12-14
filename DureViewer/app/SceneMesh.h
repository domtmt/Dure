#pragma once

#include <cstdint>
#include <vector>

#include "geom/Aabb.h"
#include "geom/Mesh.h"
#include "gfx/Renderer.h"
#include "verify/Deviation.h"
#include "zmap/ZMap.h"

namespace dure::viewer {

// 화면에 그릴 형상 하나 (정점과 인덱스)
struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices; // 비어 있으면 정점 순서대로
};

// 설계 형상: 삼각형마다 면 법선을 주고 회색으로 칠한다.
MeshData buildDesignMesh(const geom::Mesh& mesh);

// 가공 후 형상: 덱셀(Z-map)의 격자점을 이어 면을 만들고 편차에 따라 색을 칠한다.
//   공차 이내 = 녹색, 미삭(+) = 파랑, 과삭(-) = 빨강. 편차가 클수록 진하다.
// 둘레에는 bottomZ까지 내려가는 회색 옆면을 붙여 덩어리로 보이게 한다.
MeshData buildDeviationMesh(const zmap::ZMap& cut, const verify::DeviationMap& dev, double bottomZ);

// 공작물 좌표계의 원점에서 뻗는 축 (X 빨강, Y 초록, Z 파랑). 선 형상이다.
MeshData buildAxes(double length);

// 편차 색 (buildDeviationMesh와 범례가 함께 쓴다). maxExcess, maxGouge는 양수 크기.
void deviationColor(double deviation, verify::CellClass cls, double maxExcess, double maxGouge,
                    float outColor[4]);

} // namespace dure::viewer
