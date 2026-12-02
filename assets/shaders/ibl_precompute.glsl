// 使用 Vulkan Cubemap 的层顺序和面内坐标，纹理顶行对应 t = -1。
layout(push_constant) uniform IblParams
{
    uint face;
    float faceSize;
    float roughness;
} params;

vec3 cubeDirection()
{
    vec2 st = 2.0 * gl_FragCoord.xy / params.faceSize - 1.0;
    switch (params.face)
    {
        case 0: return normalize(vec3( 1.0, -st.y, -st.x));
        case 1: return normalize(vec3(-1.0, -st.y,  st.x));
        case 2: return normalize(vec3( st.x, 1.0,   st.y));
        case 3: return normalize(vec3( st.x,-1.0,  -st.y));
        case 4: return normalize(vec3( st.x,-st.y,  1.0));
        default: return normalize(vec3(-st.x, -st.y, -1.0));
    }
}

const float PI = 3.14159265359;

vec2 hammersley(uint i, uint count)
{
    return vec2(float(i) / float(count), float(bitfieldReverse(i)) * 2.3283064365386963e-10);
}

mat3 tangentFrame(vec3 n)
{
    vec3 up = abs(n.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 tangent = normalize(cross(up, n));
    return mat3(tangent, cross(n, tangent), n);
}
