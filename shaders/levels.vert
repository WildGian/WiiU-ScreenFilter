#version 330 core
layout(location=0) in vec4 aPositionUV;
layout(location=1) in vec4 aParams;
layout(location=2) in vec4 aLevels;
out vec2 uv;
out vec3 params;
out vec2 levels;
void main() {
    gl_Position = vec4(aPositionUV.xy, 0.0, 1.0);
    uv = aPositionUV.zw;
    params = aParams.xyz;
    levels = aLevels.xy;
}
