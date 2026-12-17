#version 100
// GLSL ES 1.00 (WebGL1) port of fluid_blur.fs. build.bat preloads this file AS "fluid_blur.fs".
// KEEP IN SYNC with fluid_blur.fs.
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif

varying vec2 fragTexCoord;
varying vec4 fragColor;

uniform sampler2D texture0;
uniform vec2 blurStep;   // offset between taps in UV = texel * direction * (sigma / 2)

void main() {
    // 9-tap Gaussian (weights exp(-i^2 / 8) at -4..4 steps, sigma = 2 steps) folded into 5 reads:
    // each pair of neighboring taps is one read at their weighted-average offset, which the GPU's
    // bilinear filter blends for free.
    vec4 sum = 0.20416369 * texture2D(texture0, fragTexCoord);
    sum += 0.30400536 * (texture2D(texture0, fragTexCoord + 1.40733340 * blurStep) + texture2D(texture0, fragTexCoord - 1.40733340 * blurStep));
    sum += 0.09391280 * (texture2D(texture0, fragTexCoord + 3.29421497 * blurStep) + texture2D(texture0, fragTexCoord - 3.29421497 * blurStep));
    gl_FragColor = sum;
}
