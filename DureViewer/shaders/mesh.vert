#version 450

// 모든 형상(면, 선, 화면 위 글자)에 공통으로 쓰는 정점 셰이더.

layout(push_constant) uniform PushConstants {
    mat4 mvp;   // 모델 좌표 -> 화면(클립) 좌표
    vec4 light;  // 빛이 오는 방향 (xyz). w가 1이면 법선을 정점에서 받지 않고 삼각형의 기울기에서 구한다
    vec4 center; // 화면 가운데에 오는 점 (xyz)
    vec4 map;    // 색 지도의 범위: 왼쪽 아래 모서리 (xy), 1 / 가로세로 크기 (zw). mesh_map.frag만 쓴다
} pc;

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal; // 길이 0이면 조명을 적용하지 않는다 (선, 글자)
layout(location = 2) in vec4 inColor;

layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec4 vColor;
layout(location = 2) out vec3 vRelative; // 화면 가운데 점에서 본 위치
layout(location = 3) out vec2 vMapUv;    // 색 지도 안의 위치 (0~1)

void main() {
    gl_Position = pc.mvp * vec4(inPos, 1.0);
    vNormal = inNormal;
    vColor = inColor;
    // 좌표가 큰 형상을 크게 확대해도 기울기 계산의 유효 숫자가 남도록, 화면 가운데를 뺀 작은 값으로 넘긴다.
    vRelative = inPos - pc.center.xyz;
    vMapUv = (inPos.xy - pc.map.xy) * pc.map.zw;
}
