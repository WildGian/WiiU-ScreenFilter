#version 330 core
uniform sampler2D sourceImage;
in vec2 uv;
in vec4 params;
in vec2 levels;
out vec4 fragColor;
void main() {
    vec4 c = texture(sourceImage, uv);
    float y = dot(c.rgb, vec3(0.2126, 0.7152, 0.0722));
    vec3 rgb = c.rgb * params.x + vec3(y * params.y + params.w);
    rgb = pow(clamp(rgb, 0.0, 1.0), vec3(params.z));
    rgb = clamp(rgb * levels.x, 0.0, 1.0);
    rgb = rgb + (vec3(1.0) - rgb) * levels.y;
    fragColor = vec4(clamp(rgb, 0.0, 1.0), c.a);
}
