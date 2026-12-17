#version 330
// One direction of a separable Gaussian blur on the density field (run horizontal, then vertical).
// KEEP IN SYNC with fluid_blur_web.fs.
in vec2 fragTexCoord;
out vec4 finalColor;

uniform sampler2D texture0;
uniform vec2 blurStep;   // offset between taps in UV = texel * direction * (sigma / 2)

void main() {
    // 9-tap Gaussian (weights exp(-i^2 / 8) at -4..4 steps, sigma = 2 steps) folded into 5 reads:
    // each pair of neighboring taps is one read at their weighted-average offset, which the GPU's
    // bilinear filter blends for free.
    vec4 sum = 0.20416369 * texture(texture0, fragTexCoord);
    sum += 0.30400536 * (texture(texture0, fragTexCoord + 1.40733340 * blurStep) + texture(texture0, fragTexCoord - 1.40733340 * blurStep));
    sum += 0.09391280 * (texture(texture0, fragTexCoord + 3.29421497 * blurStep) + texture(texture0, fragTexCoord - 3.29421497 * blurStep));
    finalColor = sum;
}
