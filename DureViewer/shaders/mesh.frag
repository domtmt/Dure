#version 450

// 정점 색에 간단한 조명을 곱한다. 법선이 없는 형상(선, 글자)은 색을 그대로 쓴다.

layout(push_constant) uniform PushConstants {
    mat4 mvp;
    vec4 light;
    vec4 center;
    vec4 map;
} pc;

layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec4 vColor;
layout(location = 2) in vec3 vRelative;

layout(location = 0) out vec4 outColor;

void main() {
    float shade = 1.0;
    vec3 normal = vNormal;
    if (pc.light.w > 0.5) {
        // 면 법선: 위치가 화면의 가로, 세로로 변하는 방향 둘에 모두 수직인 방향.
        // 삼각형 안에서는 어디서나 같으므로 면마다 밝기가 일정하다 (정점을 이웃 삼각형과 함께 써도 된다).
        vec3 n = cross(dFdx(vRelative), dFdy(vRelative));
        float n2 = dot(n, n);
        normal = n2 > 0.0 ? n * inversesqrt(n2) : vec3(0.0);
    }
    float len = length(normal);
    if (len > 0.001) {
        // 면의 앞뒤 구분 없이 밝기를 계산한다.
        shade = 0.35 + 0.65 * abs(dot(normal / len, normalize(pc.light.xyz)));
    }
    outColor = vec4(vColor.rgb * shade, vColor.a);
}
