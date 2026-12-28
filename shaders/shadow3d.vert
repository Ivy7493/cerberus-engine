#version 450
layout(push_constant) uniform Push { mat4 viewProj; } pc;
layout(location = 0) in vec3 inPos;
layout(location = 4) in mat4 inTransform;
void main() { gl_Position = pc.viewProj * inTransform * vec4(inPos, 1.0); }
