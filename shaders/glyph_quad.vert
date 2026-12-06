#version 440

layout(location = 0) in vec4 position;
layout(location = 1) in vec2 texel;
layout(location = 2) in vec4 color;
// x: distance-field glyph, y: colour glyph, z: blinking glyph, w: padding.
layout(location = 3) in vec4 flags;
layout(location = 0) out vec2 atlasCoord;
layout(location = 1) out vec4 ink;
layout(location = 2) out vec2 glyphKind;

layout(std140, binding = 0) uniform buf {
    mat4 modelViewMatrix;
    mat4 projectionMatrix;
    float qt_Opacity;
    float dpr;
    float maskSize;
    float blinkOpacity;
};

out gl_PerVertex { vec4 gl_Position; };

// Snap mesh origin to whole device pixels under fractional scaling.
void main()
{
    atlasCoord = texel;
    float visibility = flags.z > 0.5 ? blinkOpacity : 1.0;
    ink = color * (qt_Opacity * visibility);
    glyphKind = flags.xy;
    vec4 origin = modelViewMatrix * vec4(0.0, 0.0, 0.0, 1.0);
    vec2 shift = floor(origin.xy * dpr + 0.5) / dpr - origin.xy;
    vec4 xformed = modelViewMatrix * position;
    gl_Position = projectionMatrix * vec4(xformed.xy + shift * xformed.w, xformed.zw);
}
