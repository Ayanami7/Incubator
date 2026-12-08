#version 450
#extension GL_GOOGLE_include_directive : require

#include "frame_data.glsl"

layout(set = 0, binding = 6, std430) readonly buffer ObjectInstances
{
    ObjectInstance data[];
} instances;

layout(push_constant) uniform ShadowPushConstants
{
    uvec4 cascadeParams;
} shadowPush;

layout(location = 0) in vec3 inPosition;

void main()
{
    mat4 model = instances.data[gl_InstanceIndex].model;
    gl_Position = shadowViewProjection(shadowPush.cascadeParams.x) * model * vec4(inPosition, 1.0);
}
