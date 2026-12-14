#version 450

// 화면 위에 겹쳐 그리는 2차원 요소(배경, 판, 선, 글자)의 정점 셰이더.
// 위치는 이미 화면 좌표(-1~1)로 들어온다.

layout(location = 0) in vec2 inPos;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec4 inColor;

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;

void main() {
    gl_Position = vec4(inPos, 0.0, 1.0);
    vUv = inUv;
    vColor = inColor;
}
