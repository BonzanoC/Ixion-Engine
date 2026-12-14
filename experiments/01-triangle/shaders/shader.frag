#version 450

layout(location = 0) in vec3 fragColor;
layout(location = 0) out vec4 outColor;

void main() {
    // Tomamos el color interpolado que viene del Vertex Shader y le agregamos Alpha = 1.0
    outColor = vec4(fragColor, 1.0);
}