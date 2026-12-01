#version 450

// 选中实体轮廓掩码片元着色器：将选中网格投影区域写入 R8_UNORM 掩码（1.0）。
layout(location = 0) out vec4 maskColor;

void main()
{
    maskColor = vec4(1.0);
}
