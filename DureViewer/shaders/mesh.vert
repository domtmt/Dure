#version 450

// 모든 형상(면, 선, 화면 위 글자)에 공통으로 쓰는 정점 셰이더.

layout(push_constant) uniform PushConstants {
    mat4 mvp;   // 모델 좌표 -> 화면(클립) 좌표
    vec4 light; // 빛이 오는 방향 (xyz)
} pc;

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal; // 길이 0이면 조명을 적용하지 않는다 (선, 글자)
layout(location = 2) in vec4 inColor;

layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec4 vColor;

void main() {
    gl_Position = pc.mvp * vec4(inPos, 1.0);
    vNormal = inNormal;
    vColor = inColor;
}
