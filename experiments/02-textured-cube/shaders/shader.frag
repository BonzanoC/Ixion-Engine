#version 450

layout(location = 0) in vec3 fragColor;
layout(location = 1) in vec2 fragTexCoord;

layout(binding = 1) uniform sampler2D texSampler;

layout(location = 0) out vec4 outColor;

void main() {
    // Invertimos el eje Y de la textura (1.0 - coord.y)
    outColor = texture(texSampler, vec2(fragTexCoord.x, 1.0 - fragTexCoord.y));
}