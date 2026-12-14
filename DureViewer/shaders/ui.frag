#version 450

// 글자 텍스처의 값(0~1)을 불투명도로 쓴다.
// 단색 사각형과 선은 텍스처의 흰 점을 가리키므로 정점 색이 그대로 나온다.

layout(set = 0, binding = 0) uniform sampler2D textAtlas;

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor;

layout(location = 0) out vec4 outColor;

void main() {
    float coverage = texture(textAtlas, vUv).r;
    outColor = vec4(vColor.rgb, vColor.a * coverage);
}
