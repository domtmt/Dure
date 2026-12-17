#version 450

// 색 지도를 입혀 그리는 면 (설계 형상 위에 편차 색을 직접 표시할 때).
// mesh.frag와 같은 조명을 쓰되, 정점 색 대신 색 지도에서 읽은 색을 쓴다.
// 색 지도는 위에서 내려다본 XY 평면의 격자라서, 형상의 각 점은 자기 XY 위치의 칸 색을 받는다.

layout(push_constant) uniform PushConstants {
    mat4 mvp;
    vec4 light;
    vec4 center;
    vec4 map;
} pc;

// 색 지도: RGB에 알파가 미리 곱해져 있다. 알파 0은 값이 없는 칸(정점 색 그대로).
// 축소해 볼 때 쓰는 작은 단계들은 묶인 칸 중 가장 나쁜 칸의 색이라, 멀리서 봐도 과삭이 사라지지 않는다.
layout(set = 0, binding = 0) uniform sampler2D colorMap;

layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec4 vColor;
layout(location = 2) in vec3 vRelative;
layout(location = 3) in vec2 vMapUv;

layout(location = 0) out vec4 outColor;

void main() {
    float shade = 1.0;
    vec3 normal = vNormal;
    if (pc.light.w > 0.5) {
        vec3 n = cross(dFdx(vRelative), dFdy(vRelative));
        float n2 = dot(n, n);
        normal = n2 > 0.0 ? n * inversesqrt(n2) : vec3(0.0);
    }
    float len = length(normal);
    if (len > 0.001) {
        shade = 0.35 + 0.65 * abs(dot(normal / len, normalize(pc.light.xyz)));
    }

    vec3 color = vColor.rgb;
    // 격자 범위 안에서만 색 지도를 입힌다.
    if (all(greaterThanEqual(vMapUv, vec2(0.0))) && all(lessThanEqual(vMapUv, vec2(1.0)))) {
        vec4 m = texture(colorMap, vMapUv);
        color = color * (1.0 - m.a) + m.rgb;
    }
    outColor = vec4(color * shade, vColor.a);
}
