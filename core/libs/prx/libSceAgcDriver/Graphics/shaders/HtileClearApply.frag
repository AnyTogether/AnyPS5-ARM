#version 450

layout(push_constant) uniform Clear { float depth; } clear;

void main() {
    gl_FragDepth = clear.depth;
}
