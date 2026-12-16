#version 100
// GLSL ES 1.00 (WebGL1) port of fluid_splat.fs. build.bat preloads this file AS "fluid_splat.fs".
// KEEP IN SYNC with fluid_splat.fs.
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif

varying vec2 fragTexCoord;
varying vec4 fragColor;

uniform sampler2D texture0;     // blob kernel
uniform vec4 colDiffuse;        // blob strength (Color Overlap) in every channel
uniform float weightScale;      // vertex alpha 1.0 = this weight (alpha is 8-bit, so weights are stored scaled down)

void main() {
    float k = texture2D(texture0, fragTexCoord).a * colDiffuse.a * fragColor.a * weightScale;
    gl_FragColor = k * vec4(fragColor.rgb, 1.0);
}
