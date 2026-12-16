#version 450
#extension GL_EXT_nonuniform_qualifier : enable

layout(location = 0) in vec2 fragUv;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D uTextures[16];

layout(push_constant) uniform BindlessPush {
    uint texIndex;
} uPush;

void main() {
    outColor = texture(uTextures[nonuniformEXT(uPush.texIndex)], fragUv);
}
