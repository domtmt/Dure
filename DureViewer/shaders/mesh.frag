#version 450

// 정점 색에 간단한 조명을 곱한다. 법선이 없는 형상(선, 글자)은 색을 그대로 쓴다.

layout(push_constant) uniform PushConstants {
    mat4 mvp;
    vec4 light;
} pc;

layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec4 vColor;

layout(location = 0) out vec4 outColor;

void main() {
    float shade = 1.0;
    float len = length(vNormal);
    if (len > 0.001) {
        // 면의 앞뒤 구분 없이 밝기를 계산한다.
        shade = 0.35 + 0.65 * abs(dot(vNormal / len, normalize(pc.light.xyz)));
    }
    outColor = vec4(vColor.rgb * shade, vColor.a);
}
