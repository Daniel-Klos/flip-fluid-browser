#include "fluid_rendering.hpp"
#include "frame_timer.hpp"
#include <stdexcept>
#include <cstring>
#include <rlgl.h>
#include <algorithm>
#include <cmath>

// Names match the uniforms in fluid_composite.fs. Entries marked "unused" are from the old shader: their slots
// stay so the ids in Controls.tsx don't shift. Their location is -1, so setting them does nothing.
static const char *kShaderParamNames[FluidRenderer::P_SHADER_COUNT] = {
    "threshold", "edgeWidth", "normalSample",
    "specGradMin", "specGradMax",       // highlight noise floor / full-strength gradient
    "edgeSmooth",                       // extra smoothing radius for the surface edge, in texels
    "lumContrast",                      // darken dark colors by luminance (0 = off)
    "lightX", "lightY",
    "toneMap",                          // 0 = particle-mode colors, 1 = tanh (Shadertoy look)
    "shadeStrength",                    // unused
    "specExp", "specStrength",
    "brightness"
};

static const float kShaderParamDefaults[FluidRenderer::P_SHADER_COUNT] = {
    0.06f, 1.0f, 2.0f,
    0.02f, 0.08f,
    8.f, 0.0f,
    -0.6f, 0.55f,
    0.f,
    0.f,
    3.5f, 5.0f,
    1.0f
};

FluidRenderer::FluidRenderer(FluidState &fas): fluid_attributes(fas)
{
    int numParticles = fluid_attributes.num_particles;
    n = fluid_attributes.numY;
    radius = fluid_attributes.radius * 1.25f;
    invSpacing = 1.f / fluid_attributes.cellSpacing;

    ResizeAndUpdateMesh(fluid_attributes.num_particles);

    for (int i = 0; i < numParticles; ++i) {
        for (int k = 0; k < 3; ++k) particleDiffusionColors[3 * i + k] = baseColor[k];
    }

    if (!FileExists("white_circle.png")) {
        throw std::runtime_error("white_circle.png does not exist");
    }
    particleTexture = LoadTexture("white_circle.png");
        
    particle_texture_size = {static_cast<float>(particleTexture.width), static_cast<float>(particleTexture.height)};

    particleMaterial = LoadMaterialDefault();
    particleMaterial.maps[MATERIAL_MAP_DIFFUSE].texture = particleTexture;

    initializeColorMaps();

    // smooth (shader) rendering setup
    particleRadius = radius;

    fieldRT = MakeFieldTarget((int)(GetScreenWidth() * fieldScale), (int)(GetScreenHeight() * fieldScale));

    // metaball kernel stored at full 8-bit range; overall strength comes from the material tint below
    Image img = MakeBlobImage();
    blobTex = LoadTextureFromImage(img);
    UnloadImage(img);
    SetTextureFilter(blobTex, TEXTURE_FILTER_BILINEAR);

    blobMaterial = LoadMaterialDefault();
    blobMaterial.maps[MATERIAL_MAP_DIFFUSE].texture = blobTex;
    blobMaterial.maps[MATERIAL_MAP_DIFFUSE].color = Color{colorOverlap, colorOverlap, colorOverlap, colorOverlap};

    if (!FileExists("fluid_splat.fs")) {
        TraceLog(LOG_ERROR, "FLUID: fluid_splat.fs does not exist");
        throw std::runtime_error("fluid_splat.fs does not exist");
    }
    splatShader = LoadShader(0, "fluid_splat.fs");
    if (splatShader.id == rlGetShaderIdDefault()) {
        TraceLog(LOG_ERROR, "FLUID: fluid_splat.fs failed to compile (see the shader log above)");
        throw std::runtime_error("fluid_splat.fs failed to compile (see the raylib log)");
    }
    {
        const float ws = kMaxBlobWeight;
        SetShaderValue(splatShader, GetShaderLocation(splatShader, "weightScale"), &ws, SHADER_UNIFORM_FLOAT);
    }
    blobMaterial.shader = splatShader;

    // log before throwing: the web build has exceptions disabled, so the throw message itself is lost
    if (!FileExists("fluid_composite.fs")) {
        TraceLog(LOG_ERROR, "FLUID: fluid_composite.fs does not exist");
        throw std::runtime_error("fluid_composite.fs does not exist");
    }
    compositeShader = LoadShader(0, "fluid_composite.fs");   // default vertex shader
    if (compositeShader.id == rlGetShaderIdDefault()) {      // raylib falls back to this when compilation fails
        TraceLog(LOG_ERROR, "FLUID: fluid_composite.fs failed to compile (see the shader log above)");
        throw std::runtime_error("fluid_composite.fs failed to compile (see the raylib log)");
    }
    if (!FileExists("fluid_blur.fs")) {
        TraceLog(LOG_ERROR, "FLUID: fluid_blur.fs does not exist");
        throw std::runtime_error("fluid_blur.fs does not exist");
    }
    blurShader = LoadShader(0, "fluid_blur.fs");
    if (blurShader.id == rlGetShaderIdDefault()) {
        TraceLog(LOG_ERROR, "FLUID: fluid_blur.fs failed to compile (see the shader log above)");
        throw std::runtime_error("fluid_blur.fs failed to compile (see the raylib log)");
    }
    blurStepLoc = GetShaderLocation(blurShader, "blurStep");
    blurRT = MakeFieldTarget(fieldRT.texture.width, fieldRT.texture.height);

    texelLoc = GetShaderLocation(compositeShader, "texel");
    restDensityLoc = GetShaderLocation(compositeShader, "restDensity");
    fieldScaleLoc = GetShaderLocation(compositeShader, "fieldScale");
    UpdateTexelUniform();

    for (int id = 0; id < P_SHADER_COUNT; ++id) {
        paramLoc[id] = GetShaderLocation(compositeShader, kShaderParamNames[id]);
        setParam(id, kShaderParamDefaults[id]);
    }

    // non-shader params mirror the member defaults
    params[P_FIELD_SCALE]     = fieldScale;
    params[P_BLOB_POWER]      = blobPower;
    params[P_RESET_RATE]      = resetRate;
    params[P_DIFFUSION_RATIO] = diffusionRatio;
    params[P_REST_DENSITY]    = restDensityMul;
    params[P_BLUR_RADIUS]     = blurRadius;
    params[P_SMOOTH_LAMBDA]   = smoothLambda;
    params[P_SMOOTH_RADIUS]   = smoothRadiusMul;
    params[P_ANISO_STRENGTH]  = anisoStrength;
    params[P_ANISO_RADIUS]    = anisoRadiusMul;
    params[P_ANISO_MAX_RATIO] = anisoMaxRatio;
    params[P_ANISO_MIN_NEIGHBORS] = (float)anisoMinNeighbors;
    params[P_DROPLET_SIZE]    = dropletSize;
    params[P_INTERIOR_MARGIN] = (float)interiorMargin;
    for (int k = 0; k < 3; ++k) {
        params[P_BASE_R + k] = baseColor[k];
        params[P_FOAM_R + k] = foamColor[k];
    }

    setSmoothRendering(smoothRendering);
}


FluidRenderer::~FluidRenderer() {
    UnloadTexture(particleTexture);
    UnloadRenderTexture(fieldRT);
    UnloadRenderTexture(blurRT);
    UnloadTexture(blobTex);
    UnloadShader(compositeShader);
    UnloadShader(blurShader);
    UnloadShader(splatShader);
}



float FluidRenderer::lerp(float a, float b, float alpha) {
    return (1.f - alpha) * a + b * alpha;
}



float FluidRenderer::CalculateInterpolation() {
    return fluid_attributes.frame_context.setDT / fluid_attributes.frame_context.trueDT;
}



void FluidRenderer::InterpolatePositions(float alpha) {
    for (int i = 0; i < fluid_attributes.num_particles; ++i) {
        fluid_attributes.renderPositions[2 * i] = lerp(
            fluid_attributes.renderPositions[2 * i],
            fluid_attributes.positions[2 * i],
            alpha
        );
        fluid_attributes.renderPositions[2 * i + 1] = lerp(
            fluid_attributes.renderPositions[2 * i + 1],
            fluid_attributes.positions[2 * i + 1],
            alpha
        );
    }
}



void FluidRenderer::initializeColorMaps() {
    // lerp between the values in colorMap to create a gradient array 
    float num_colors = velColorMap.size() - 1; // number of colors - 1
    float num_steps = 1.f * velGradient.size() / num_colors; //num_steps = 50 * key_range
    int index = 0;
    for (int i = 0; i < num_colors; ++i) {  
        for (int x = 0; x < num_steps; ++x) {
            float t = 1.f * x / num_steps;  // Interpolation factor
            // lerp for r, g, b values between colorMap[i] and colorMap [i+1]
            int r = (int)(velColorMap[i][0] * (1 - t) + velColorMap[i + 1][0] * t);
            int g = (int)(velColorMap[i][1] * (1 - t) + velColorMap[i + 1][1] * t);
            int b = (int)(velColorMap[i][2] * (1 - t) + velColorMap[i + 1][2] * t);
            velGradient[index] = std::array<int, 3>{r, g, b};

            r = (int)(tempMap[i][0] * (1 - t) + tempMap[i + 1][0] * t);
            g = (int)(tempMap[i][1] * (1 - t) + tempMap[i + 1][1] * t);
            b = (int)(tempMap[i][2] * (1 - t) + tempMap[i + 1][2] * t);
            tempGradient[index] = std::array<int, 3>{r, g, b};

            r = (int)(vortColorMap[i][0] * (1 - t) + vortColorMap[i + 1][0] * t);
            g = (int)(vortColorMap[i][1] * (1 - t) + vortColorMap[i + 1][1] * t);
            b = (int)(vortColorMap[i][2] * (1 - t) + vortColorMap[i + 1][2] * t);
            vortGradient[index] = std::array<int, 3>{r, g, b};

            r = (int)(densityMap[i][0] * (1 - t) + densityMap[i + 1][0] * t);
            g = (int)(densityMap[i][1] * (1 - t) + densityMap[i + 1][1] * t);
            b = (int)(densityMap[i][2] * (1 - t) + densityMap[i + 1][2] * t);
            densityGradient[index] = std::array<int, 3>{r, g, b};

            index++;
        }
    }
}



// positions ----------------------------------------------------------------------------------------------------------
void FluidRenderer::writePosition(int vertexIdx, float left, float top, float right, float bottom, std::vector<float>& verts) {
    // top left
    verts[3 * vertexIdx] =  left;
    verts[3 * vertexIdx + 1] =  top;
    verts[3 * vertexIdx + 2] =  0.0f;

    // top right
    verts[3 * (vertexIdx + 1)] = right;
    verts[3 * (vertexIdx + 1) + 1] = top;
    verts[3 * (vertexIdx + 1) + 2] = 0.0f;

    // bottom right
    verts[3 * (vertexIdx + 2)] = right;
    verts[3 * (vertexIdx + 2) + 1] = bottom;
    verts[3 * (vertexIdx + 2) + 2] = 0.0f;

    // bottom left
    verts[3 * (vertexIdx + 3)] = left;
    verts[3 * (vertexIdx + 3) + 1] = bottom;
    verts[3 * (vertexIdx + 3) + 2] = 0.0f;
}



void FluidRenderer::writePositions(int start, int end) {
    const std::vector<float> &pos = useSmoothedPositions ? smoothedPositions : fluid_attributes.renderPositions;
    for (int i = start; i < end; ++i) {
        int quadIdx = i;
        int vertexIdx = quadIdx * 4;

        float px = pos[2 * i];
        float py = pos[2 * i + 1];

        if (useAnisoKernels) {
            // rotated quad: center +- axis1 +- axis2. Corner order matches the axis-aligned case
            // (TL, TR, BR, BL with axis1 = +x, axis2 = +y), so the circle texture maps to the ellipse.
            const float ux = kernelAxes[4 * i],     uy = kernelAxes[4 * i + 1];
            const float vx = kernelAxes[4 * i + 2], vy = kernelAxes[4 * i + 3];
            float *v = &particleVertices[3 * vertexIdx];
            v[0]  = px - ux + vx;  v[1]  = py - uy + vy;  v[2]  = 0.f;
            v[3]  = px + ux + vx;  v[4]  = py + uy + vy;  v[5]  = 0.f;
            v[6]  = px + ux - vx;  v[7]  = py + uy - vy;  v[8]  = 0.f;
            v[9]  = px - ux - vx;  v[10] = py - uy - vy;  v[11] = 0.f;
            continue;
        }

        float left = px - radius;
        float right = px + radius;
        float top = py + radius;
        float bottom = py - radius;

        writePosition(vertexIdx, left, top, right, bottom, particleVertices);
    }
}



void FluidRenderer::UpdateParticlePositionsMulti(int start, int end) {
    writePositions(start, end);
}
// ------------------------------------------------------------------------------------------------------------



// colors ------------------------------------------------------------------------------------------------------------
void FluidRenderer::GetParticleDiffusionColor(int particleIdx, int &r, int &g, int &b) {
    // fade each channel toward the base water color
    for (int k = 0; k < 3; ++k) {
        float &ch = particleDiffusionColors[3 * particleIdx + k];
        const float target = baseColor[k];
        if (ch < target)      ch = std::min(ch + resetRate, target);
        else if (ch > target) ch = std::max(ch - resetRate, target);
    }

    const int xi = clamp(std::floor(fluid_attributes.positions[2 * particleIdx] * invSpacing), 1, fluid_attributes.numX - 1);
    const int yi = clamp(std::floor(fluid_attributes.positions[2 * particleIdx + 1] * invSpacing), 1, fluid_attributes.numY - 1);
    const int cellNr = xi * n + yi;

    // this just says, if a particle is near a wall, don't let it become white. Shouldn't need this in a perfect fluid sim
    // (fixes problem of particles always being white next to walls because boundary is pushing them too far out
    //  and making near-solid walls have too little density)
    auto &cellTypes = fluid_attributes.cellType;
    if (cellTypes[cellNr - fluid_attributes.numY] == fluid_attributes.SOLID ||
        cellTypes[cellNr + fluid_attributes.numY] == fluid_attributes.SOLID ||
        cellTypes[cellNr - 1]                     == fluid_attributes.SOLID ||
        cellTypes[cellNr + 1]                     == fluid_attributes.SOLID) 
    {
        r = particleDiffusionColors[3 * particleIdx];
        g = particleDiffusionColors[3 * particleIdx + 1];
        b = particleDiffusionColors[3 * particleIdx + 2];   
        return;
    }

    const float d0 = fluid_attributes.particleRestDensity;
    if (d0 > 0.f && fluid_attributes.particleAges[particleIdx] > fluid_attributes.age_constant - 1) {
        const float relDensity = this->fluid_attributes.cellDensities[cellNr] / d0;
        if (relDensity > 0 && relDensity < diffusionRatio) { 
            for (int k = 0; k < 3; ++k) particleDiffusionColors[3 * particleIdx + k] = foamColor[k];
        }
    }

    r = particleDiffusionColors[3 * particleIdx];
    g = particleDiffusionColors[3 * particleIdx + 1];
    b = particleDiffusionColors[3 * particleIdx + 2];
}



void FluidRenderer::GetParticleVelocityColor(int particleIdx, int &r, int &g, int &b) {
    int vel = static_cast<int>((fluid_attributes.velocities[2 * particleIdx] * fluid_attributes.velocities[2 * particleIdx] + fluid_attributes.velocities[2 * particleIdx + 1] * fluid_attributes.velocities[2 * particleIdx + 1]) / 15000); // 15000
            
    vel = clamp(vel, 0, velGradient.size() - 1); 
            
    r = velGradient[vel][0];
    g = velGradient[vel][1];
    b = velGradient[vel][2];
}



void FluidRenderer::GetParticleVorticityColor(int particleIdx, int &r, int &g, int &b) {
    int cellX = fluid_attributes.positions[2 * particleIdx] / fluid_attributes.cellSpacing;
    int cellY = fluid_attributes.positions[2 * particleIdx + 1] / fluid_attributes.cellSpacing;

    int vort = static_cast<int>(fluid_attributes.calcVorticity(cellX, cellY)); // * 5 for curl

    vort = clamp(vort, 0, vortGradient.size() - 1);

    r = vortGradient[vort][0];
    g = vortGradient[vort][1];
    b = vortGradient[vort][2];
}



void FluidRenderer::GetParticleTemperatureColor(int particleIdx, int &r, int &g, int &b) {
    float temp = std::abs(fluid_attributes.temperatures[particleIdx]);

    if (temp < 30 && fluid_attributes.fireActive) {
        temp = 0.f;
    }

    size_t tempidx = std::min(tempGradient.size() - 1, static_cast<size_t>(temp));

    r = tempGradient[tempidx][0];
    g = tempGradient[tempidx][1];
    b = tempGradient[tempidx][2];
}



void FluidRenderer::GetParticleDensityColor(int particleIdx, int &r, int &g, int &b) {
    int cellX = fluid_attributes.positions[2 * particleIdx] / fluid_attributes.cellSpacing;
    int cellY = fluid_attributes.positions[2 * particleIdx + 1] / fluid_attributes.cellSpacing;

    // normal
    int densityIdx = static_cast<int>(fluid_attributes.cellDensities[cellX * fluid_attributes.n + cellY]) * 25;

    // density projection
    //int halfIdx = densityGradient.size() / 2;
    //int offset = 1.f - fluid_attributes.cellDensities[cellX * fluid_attributes.n + cellY];
    //int densityIdx = halfIdx - offset * 35;

    int idx = clamp(densityIdx, 0, densityGradient.size() - 1);

    r = densityGradient[idx][0];
    g = densityGradient[idx][1];
    b = densityGradient[idx][2];
}


/*void FluidRenderer::GetParticleDebugColor(int particleIdx, int &r, int &g, int &b) {
    if (fluid_attributes.debug[particleIdx]) {
        r = 0;
        g = 255;
        b = 0;
    }
    else {
        r = 255;
        g = 0;
        b = 0;
    }
}*/


void FluidRenderer::writeColor(int vertexIdx, int r, int g, int b, unsigned char a) {
    for (int v = 0; v < 4; ++v) {
        particleColors[4 * (vertexIdx + v)] = r;
        particleColors[4 * (vertexIdx + v) + 1] = g;
        particleColors[4 * (vertexIdx + v) + 2] = b;
        particleColors[4 * (vertexIdx + v) + 3] = a;
    }
}



void FluidRenderer::writeColors(int start, int end) {
    for (int i = start; i < end; ++i) {
        int quadIdx = i;
        int vertexIdx = quadIdx * 4;

        int r = 0;
        int g = 0;
        int b = 0;
        switch (renderMode) {
            case 0:
                GetParticleDiffusionColor(i, r, g, b);
                break;
            case 1:
                GetParticleVelocityColor(i, r, g, b);
                break;
            case 2:
                GetParticleVorticityColor(i, r, g, b);
                break;
            case 3:
                GetParticleTemperatureColor(i, r, g, b);
                break;
            case 4:
                GetParticleDensityColor(i, r, g, b);
                break;
            /*case 5:
                GetParticleDebugColor(i, r, g, b);
                break;*/
        }

        // smooth mode: alpha = blob weight / kMaxBlobWeight (decoded in fluid_splat.fs); sprites: opaque
        unsigned char a = 255;
        if (smoothRendering) {
            const float w = i < (int)blobWeights.size() ? blobWeights[i] : 1.f;
            a = (unsigned char)std::lround(std::min(std::max(w / kMaxBlobWeight, 0.f), 1.f) * 255.f);
        }
        writeColor(vertexIdx, r, g, b, a);
    }
}



void FluidRenderer::UpdateParticleColorsMulti(int start, int end) {
    writeColors(start, end);
}
// ------------------------------------------------------------------------------------------------------------



void FluidRenderer::ResizeAndUpdateMesh(int newCount) {

    int oldCount = particleVertices.size() / 12;

    if (oldCount == newCount) return;

    particleVertices.resize(newCount * 4 * 3);   // 4 vertices per Quad, 3 floats per vertex
    particleTexCoords.resize(newCount * 4 * 2);
    particleColors.resize(newCount * 4 * 4);
    particleIndices.resize(newCount * 6);

    particleDiffusionColors.resize(3 * newCount);
    // debug_condition.resize(newCount);


    // takes care of info for ALL MESHES; particleIndices, particleTexCoords, particlePositions, and ParticleColors exist outside of the master mesh structure
    InitializeQuadsMulti(oldCount, newCount, particleIndices, particleTexCoords);
    UpdateParticlePositionsMulti(oldCount, newCount);
    UpdateParticleColorsMulti(oldCount, newCount);

    // take care of remaking the meshes structure and updating all counts
    particleMesh.ResizeAndUpdateMesh(oldCount, newCount, particleVertices, particleTexCoords, particleIndices, particleColors);
}



void FluidRenderer::replaceParticleWithEnd(int removeIdx, int endIdx) {
    float replacingPx = fluid_attributes.positions[2 * endIdx];
    float replacingPy = fluid_attributes.positions[2 * endIdx + 1];

    int replacedVertexIdx = removeIdx * 4;

    float left = replacingPx - radius;
    float right = replacingPx + radius;
    float top = replacingPy + radius;
    float bottom = replacingPy - radius;

    writePosition(replacedVertexIdx, left, top, right, bottom, particleVertices);
}



void FluidRenderer::DrawParticles() {
    particleMesh.DrawQuads(particleMaterial, fluid_attributes.frame_context.transform);
}



// Field value inside calm fluid, so the shader knows what "normal" density looks like.
// = (particles per unit area) * (integral of one blob), which is pi * R^2 / (power + 1) for (1 - r^2)^power.
float FluidRenderer::CalculateRestDensity() const {
    const float d0 = fluid_attributes.particleRestDensity;   // particles per cell; 0 until the sim has measured it
    if (d0 <= 0.f) return restDensityMul;

    const float blobArea = PI * radius * radius / (blobPower + 1.f);
    const float strength = colorOverlap / 255.f;
    return restDensityMul * strength * d0 * invSpacing * invSpacing * blobArea;
}



void FluidRenderer::DrawFluidSmooth() {
    // follow window resizes
    if (fieldRT.texture.width  != (int)(GetScreenWidth() * fieldScale) ||
        fieldRT.texture.height != (int)(GetScreenHeight() * fieldScale)) {
        RecreateField();
    }

    const float restDensity = std::max(CalculateRestDensity(), 1e-3f);
    SetShaderValue(compositeShader, restDensityLoc, &restDensity, SHADER_UNIFORM_FLOAT);

    // same transform you already use, scaled to the smaller target
    Matrix m = MatrixMultiply(fluid_attributes.frame_context.transform,
                              MatrixScale(fieldScale, fieldScale, 1.f));

    BeginTextureMode(fieldRT);
        ClearBackground(BLANK);
        rlSetBlendFactors(RL_ONE, RL_ONE, RL_FUNC_ADD);   // pure additive, including alpha
        BeginBlendMode(BLEND_CUSTOM);
            particleMesh.DrawQuads(blobMaterial, m);
        EndBlendMode();
    EndTextureMode();

    BlurField();

    BeginShaderMode(compositeShader);
        DrawTexturePro(fieldRT.texture,
                       {0, 0, (float)fieldRT.texture.width, -(float)fieldRT.texture.height},
                       {0, 0, (float)GetScreenWidth(), (float)GetScreenHeight()},
                       {0, 0}, 0.f, WHITE);
    EndShaderMode();
}



// Two-pass Gaussian blur of the accumulated field, in place: fieldRT -> blurRT (horizontal), blurRT -> fieldRT
// (vertical). Smooths out the per-particle ripple in the summed blobs, which otherwise shows up as a scalloped
// edge and a highlight on every particle. Both draws flip Y (negative source height), so the two flips cancel.
float FluidRenderer::WorldToFieldTexels() const {
    const Matrix &t = fluid_attributes.frame_context.transform;
    return std::sqrt(t.m0 * t.m0 + t.m1 * t.m1) * fieldScale;
}

// Blur width follows the particle spacing as it appears in the field texture, so the lumps between
// particles are removed at any zoom level or field resolution, without washing out larger waves.
// Spacing = cell size / sqrt(particles per cell); before the sim has measured that, assume 2x2 per cell.
// Returns 0 when the blur is off.
float FluidRenderer::BlurSigmaTexels() const {
    if (blurRadius <= 0.f) return 0.f;
    const float d0 = fluid_attributes.particleRestDensity;
    const float spacingWorld = fluid_attributes.cellSpacing / std::sqrt(d0 > 0.f ? d0 : 4.f);
    const float sigma = std::min(blurRadius * spacingWorld * WorldToFieldTexels(), 12.f);   // taps get gappy beyond this
    return sigma < 0.25f ? 0.f : sigma;
}

// Field value at the center of ONE isolated particle after the blur, relative to calm fluid (the units of
// `threshold`). Blob kernel (1 - (r/R)^2)^power convolved with the Gaussian blur, evaluated at r = 0:
//   peak = tint * integral_0^R k(r) * exp(-r^2 / 2 sigma^2) * r / sigma^2 dr
float FluidRenderer::LoneParticlePeak() const {
    const float tint = colorOverlap / 255.f;
    const float R = radius * WorldToFieldTexels();
    const float sigma = BlurSigmaTexels();
    float atten = 1.f;
    if (sigma > 0.f && R > 0.f) {
        const int S = 64;
        const float dr = R / S, inv2s2 = 0.5f / (sigma * sigma);
        atten = 0.f;
        for (int k = 0; k < S; ++k) {
            const float r = (k + 0.5f) * dr;
            const float q = r / R;
            atten += std::pow(1.f - q * q, blobPower) * std::exp(-r * r * inv2s2) * r * dr;
        }
        atten /= sigma * sigma;
    }
    return tint * atten / std::max(CalculateRestDensity(), 1e-3f);
}



void FluidRenderer::BlurField() {
    if (blurRadius <= 0.f) return;

    const float w = (float)fieldRT.texture.width;
    const float h = (float)fieldRT.texture.height;

    const float sigma = BlurSigmaTexels();
    if (sigma <= 0.f) return;
    const float stepTexels = 0.5f * sigma;   // the shader's 9 taps cover +-2 sigma

    auto pass = [&](RenderTexture2D &src, RenderTexture2D &dst, Vector2 step) {
        BeginTextureMode(dst);
            ClearBackground(BLANK);
            rlSetBlendFactors(RL_ONE, RL_ZERO, RL_FUNC_ADD);   // overwrite: no blending of the field values
            BeginBlendMode(BLEND_CUSTOM);
                SetShaderValue(blurShader, blurStepLoc, &step, SHADER_UNIFORM_VEC2);
                BeginShaderMode(blurShader);
                    DrawTexturePro(src.texture, {0, 0, w, -h}, {0, 0, w, h}, {0, 0}, 0.f, WHITE);
                EndShaderMode();
            EndBlendMode();
        EndTextureMode();
    };

    pass(fieldRT, blurRT, {stepTexels / w, 0.f});
    pass(blurRT, fieldRT, {0.f, stepTexels / h});
}



namespace {
// Neighbor sums of one particle (see UpdateBlobKernels). The particle itself is included: weight 1, zero offset.
struct NeighborSums {
    float s0, s1, s2;                   // smoothing: W, sum w dx, sum w dy
    float a0, a1, a2, a3, a4, a5;       // covariance: W, sum w dx, sum w dy, sum w dx^2, sum w dx dy, sum w dy^2
    float count;                        // neighbors within the covariance radius, the particle itself included
};

// Sums over the particles in the index ranges [rB[r], rE[r]) of X/Y, which hold all candidates within the
// larger radius. Particles outside a radius get weight 0. Kernel w = 1 - (d/h)^3.
inline NeighborSums GatherNeighbors(const float *X, const float *Y, const int *rB, const int *rE, int nr,
                                    float xi, float yi, float invHs, float invHa, float hs2, float ha2) {
    NeighborSums n = {};
    for (int r = 0; r < nr; ++r) {
        for (int j = rB[r]; j < rE[r]; ++j) {
            const float dx = X[j] - xi, dy = Y[j] - yi, d2 = dx * dx + dy * dy;
            const float d = std::sqrt(d2);
            const float qs = d * invHs, qa = d * invHa;
            const float ws = d2 < hs2 ? 1.f - qs * qs * qs : 0.f;
            const float in = d2 < ha2 ? 1.f : 0.f;
            const float wa = in * (1.f - qa * qa * qa);
            n.s0 += ws; n.s1 += ws * dx; n.s2 += ws * dy;
            n.a0 += wa; n.a1 += wa * dx; n.a2 += wa * dy;
            n.a3 += wa * dx * dx; n.a4 += wa * dx * dy; n.a5 += wa * dy * dy;
            n.count += in;
        }
    }
    return n;
}
}   // namespace

// Marks every grid cell within `margin` cells (square neighborhood) of an AIR cell. Solid cells don't count
// as air: fluid against a wall has no visible surface there. Two separable passes of a running window count.
void FluidRenderer::BuildNearAirMask(int margin) {
    const int nx = fluid_attributes.numX, ny = fluid_attributes.numY;
    const std::vector<uint8_t> &type = fluid_attributes.cellType;
    nearAirMask.assign((size_t)nx * ny, 0);
    nearAirScratch.assign((size_t)nx * ny, 0);

    // pass 1, along y (cells of one column are contiguous: idx = x * ny + y): air within +-margin rows
    for (int x = 0; x < nx; ++x) {
        const int base = x * ny;
        int count = 0;
        for (int y = 0; y < std::min(margin, ny); ++y) count += type[base + y] == fluid_attributes.AIR;
        for (int y = 0; y < ny; ++y) {
            const int add = y + margin, drop = y - margin - 1;
            if (add < ny)   count += type[base + add] == fluid_attributes.AIR;
            if (drop >= 0)  count -= type[base + drop] == fluid_attributes.AIR;
            nearAirScratch[base + y] = count > 0;
        }
    }
    // pass 2, along x: any column within +-margin that has air near this row
    for (int y = 0; y < ny; ++y) {
        int count = 0;
        for (int x = 0; x < std::min(margin, nx); ++x) count += nearAirScratch[x * ny + y];
        for (int x = 0; x < nx; ++x) {
            const int add = x + margin, drop = x - margin - 1;
            if (add < nx)   count += nearAirScratch[add * ny + y];
            if (drop >= 0)  count -= nearAirScratch[drop * ny + y];
            nearAirMask[x * ny + y] = count > 0;
        }
    }
}

// Blob kernels from Yu & Turk, "Reconstructing Surfaces of Particle-Based Fluids Using Anisotropic Kernels".
// One neighbor pass computes both:
//  * position smoothing:  mean_i = sum_j w_ij x_j / sum_j w_ij,  w = 1 - (d/h)^3,  x_i' = lerp(x_i, mean_i, lambda)
//    (surface particles that stick out get pulled into line)
//  * anisotropy: weighted covariance C_i of the neighbors around their mean. Its eigenvectors are the directions
//    the neighbors spread along; the blob becomes an ellipse with those axes. At the surface the neighbors spread
//    along it but not across, so the blob flattens into the surface and neighboring blobs merge into a smooth line.
// Only the drawn blobs change; the simulation and renderPositions are untouched.
//
// Neighbor search: bins are columns of width h split into rows of h / kRowsPerH, stored column by column, so
// the rows within h of a particle in one column are ONE contiguous run of the sorted arrays: 3 runs per
// particle. Each particle gathers its own sums (no writes to its neighbors).
void FluidRenderer::UpdateBlobKernels() {
    const int N = fluid_attributes.num_particles;
    const std::vector<float> &P = fluid_attributes.renderPositions;
    smoothedPositions.resize(2 * N);
    if (useAnisoKernels) kernelAxes.resize(4 * N);
    if (N == 0) return;

    const bool doSmooth = useSmoothedPositions;
    const bool doAniso  = useAnisoKernels;
    const float hs = std::max(smoothRadiusMul, 0.25f) * fluid_attributes.cellSpacing;   // smoothing radius
    const float ha = std::max(anisoRadiusMul, 0.25f) * fluid_attributes.cellSpacing;    // covariance radius
    const float invHs = 1.f / hs, invHa = 1.f / ha;
    const float hs2 = hs * hs, ha2 = ha * ha;

    // bins must reach every neighbor of either radius that is in use
    constexpr int kRowsPerH = 2;
    const float h = std::max(doSmooth ? hs : 0.f, doAniso ? ha : 0.f);
    const float invH = 1.f / h;
    const float invRowH = kRowsPerH / h;
    const int bx = std::max(1, (int)std::ceil(fluid_attributes.frame_context.WIDTH * invH) + 1);
    const int by = std::max(1, (int)std::ceil(fluid_attributes.frame_context.HEIGHT * invRowH) + 1);

    auto binX = [&](float x) { return std::min(std::max((int)(x * invH), 0), bx - 1); };
    auto binY = [&](float y) { return std::min(std::max((int)(y * invRowH), 0), by - 1); };

    // counting sort of the particles into the bins
    binStart.assign(bx * by + 1, 0);
    binParticles.resize(N);
    binOfParticle.resize(N);
    for (int i = 0; i < N; ++i) {
        const int b = binX(P[2 * i]) * by + binY(P[2 * i + 1]);
        binOfParticle[i] = b;
        binStart[b + 1]++;
    }
    for (int b = 0; b < bx * by; ++b) binStart[b + 1] += binStart[b];
    std::vector<int> &fill = binParticlesFill;
    fill.assign(binStart.begin(), binStart.end() - 1);
    for (int i = 0; i < N; ++i) binParticles[fill[binOfParticle[i]]++] = i;

    // positions in bin order, so each particle's candidate runs are contiguous in memory
    sortedX.resize(N);
    sortedY.resize(N);
    for (int k = 0; k < N; ++k) {
        const int i = binParticles[k];
        sortedX[k] = P[2 * i];
        sortedY[k] = P[2 * i + 1];
    }
    const float *X = sortedX.data(), *Y = sortedY.data();

    const float lambda = std::min(std::max(smoothLambda, 0.f), 1.f);
    const float maxRatio = std::max(anisoMaxRatio, 1.f);
    const bool fullStrength = anisoStrength >= 1.f;
    const float R = radius;   // blob radius in smooth mode; ellipse area stays pi * R^2

    // ---- droplet size: blob weight from how crowded each particle is ----
    // W = weighted neighbor sum (self = 1). W_full ~ half of what a particle inside calm fluid gets
    // (d0 per cell * integral of w over the disc = d0 * 0.6 * pi * (h / cell)^2); at or above it, weight 1.
    // A lone particle (W = 1) gets weight wLone, chosen so its blurred peak = dropletSize * threshold.
    const bool doDroplet = dropletSize > 0.f;
    blobWeights.resize(N);
    float wLone = 1.f, wFull = 2.f;
    if (doDroplet) {
        const float d0 = fluid_attributes.particleRestDensity > 0.f ? fluid_attributes.particleRestDensity : 4.f;
        const float hw = doAniso ? ha : hs;
        const float hc = hw / fluid_attributes.cellSpacing;
        wFull = std::max(0.5f * d0 * 0.6f * PI * hc * hc, 1.5f);
        const float peak = LoneParticlePeak();
        wLone = std::min(std::max(dropletSize * params[P_THRESHOLD] / std::max(peak, 1e-4f), 0.05f), kMaxBlobWeight);
    }

    // interior skip (see interiorMargin). +1 cell: the cell types come from the sim step, the drawn positions
    // may be up to a step behind.
    const bool skipInterior = interiorMargin > 0;
    if (skipInterior) BuildNearAirMask(interiorMargin + 1);
    const int gnx = fluid_attributes.numX, gny = fluid_attributes.numY;
    const float invSpacing = fluid_attributes.invSpacing;
    int numFull = 0;

    for (int cx = 0; cx < bx; ++cx) {
        for (int cy = 0; cy < by; ++cy) {
            const int b = cx * by + cy;
            const int bBeg = binStart[b], bEnd = binStart[b + 1];
            if (bBeg == bEnd) continue;

            // the candidate runs: rows cy +- kRowsPerH in columns cx - 1 .. cx + 1
            int rB[3], rE[3], nr = 0;
            const int y0 = std::max(cy - kRowsPerH, 0), y1 = std::min(cy + kRowsPerH, by - 1);
            for (int c = std::max(cx - 1, 0); c <= std::min(cx + 1, bx - 1); ++c) {
                rB[nr] = binStart[c * by + y0];
                rE[nr] = binStart[c * by + y1 + 1];
                ++nr;
            }

            for (int k = bBeg; k < bEnd; ++k) {
                const int i = binParticles[k];
                const float xi = X[k], yi = Y[k];

                if (skipInterior) {
                    const int gx = std::min(std::max((int)(xi * invSpacing), 0), gnx - 1);
                    const int gy = std::min(std::max((int)(yi * invSpacing), 0), gny - 1);
                    if (!nearAirMask[gx * gny + gy]) {
                        // interior: as if fully surrounded (droplet weight 1), unsmoothed, round
                        blobWeights[i] = 1.f;
                        smoothedPositions[2 * i]     = xi;
                        smoothedPositions[2 * i + 1] = yi;
                        if (doAniso) {
                            kernelAxes[4 * i]     = R;   kernelAxes[4 * i + 1] = 0.f;
                            kernelAxes[4 * i + 2] = 0.f; kernelAxes[4 * i + 3] = R;
                        }
                        continue;
                    }
                }
                ++numFull;

                const NeighborSums a = GatherNeighbors(X, Y, rB, rE, nr, xi, yi, invHs, invHa, hs2, ha2);

                if (doDroplet) {
                    const float W = doAniso ? a.a0 : a.s0;
                    float t = std::min(std::max((W - 1.f) / (wFull - 1.f), 0.f), 1.f);
                    t = t * t * (3.f - 2.f * t);
                    blobWeights[i] = wLone + (1.f - wLone) * t;
                } else {
                    blobWeights[i] = 1.f;
                }

                // ---- position smoothing (s0 >= 1: the particle itself) ----
                if (doSmooth) {
                    smoothedPositions[2 * i]     = xi + lambda * (a.s1 / a.s0);
                    smoothedPositions[2 * i + 1] = yi + lambda * (a.s2 / a.s0);
                } else {
                    smoothedPositions[2 * i]     = xi;
                    smoothedPositions[2 * i + 1] = yi;
                }

                if (!doAniso) continue;

                // ---- anisotropic kernel ----
                float ratio = 1.f;                 // long axis / short axis of the ellipse
                float e1x = 1.f, e1y = 0.f;        // long-axis direction
                const int neighbors = (int)(a.count - 1.f + 0.5f);   // not counting the particle itself
                if (neighbors >= anisoMinNeighbors) {
                    // covariance about the weighted mean: C = E[d d^T] - E[d] E[d]^T
                    const float invW = 1.f / a.a0;
                    const float mx = a.a1 * invW, my = a.a2 * invW;
                    const float cxx = a.a3 * invW - mx * mx;
                    const float cxy = a.a4 * invW - mx * my;
                    const float cyy = a.a5 * invW - my * my;

                    // closed-form eigen decomposition of the symmetric 2x2 matrix
                    const float half = 0.5f * (cxx + cyy);
                    const float disc = std::sqrt(0.25f * (cxx - cyy) * (cxx - cyy) + cxy * cxy);
                    const float l1 = half + disc;                    // larger variance: along the spread
                    const float l2 = std::max(half - disc, 0.f);     // smaller variance: across it
                    if (l1 > 1e-12f) {
                        // eigenvector of l1 without trig: (C - l1 I) (l1 - cyy, cxy) = 0
                        float vx = l1 - cyy, vy = cxy;
                        const float len2 = vx * vx + vy * vy;
                        if (len2 > 1e-24f) {
                            const float inv = 1.f / std::sqrt(len2);
                            e1x = vx * inv; e1y = vy * inv;
                        }   // else: (nearly) isotropic and axis-aligned; keep (1, 0)
                        // axis lengths follow the standard deviations; capped so blobs don't become needles
                        const float sd1 = std::sqrt(l1);
                        const float sd2 = std::max(std::sqrt(l2), sd1 / maxRatio);
                        ratio = fullStrength ? sd1 / sd2 : std::pow(sd1 / sd2, anisoStrength);
                    }
                }
                // same area as the circle: a1 * a2 = R^2
                const float s = std::sqrt(ratio);
                const float a1 = R * s, a2 = R / s;
                kernelAxes[4 * i]     =  a1 * e1x;
                kernelAxes[4 * i + 1] =  a1 * e1y;
                kernelAxes[4 * i + 2] = -a2 * e1y;   // perpendicular to e1, rotated +90 degrees
                kernelAxes[4 * i + 3] =  a2 * e1x;
            }
        }
    }
    g_frameTimer.fullParticleFraction = (double)numFull / N;
}



void FluidRenderer::render_fluid() {
    float alpha = CalculateInterpolation();
    InterpolatePositions(alpha);

    FrameTimer &timer = g_frameTimer;

    useSmoothedPositions = smoothRendering && smoothLambda > 0.f;
    useAnisoKernels      = smoothRendering && anisoStrength > 0.f;
    {
        FrameTimer::Scope t(timer, FrameTimer::NEIGHBORS);
        if (useSmoothedPositions || useAnisoKernels) UpdateBlobKernels();
        else blobWeights.assign(fluid_attributes.num_particles, 1.f);   // droplet size needs the neighbor pass
    }

    {
        FrameTimer::Scope t(timer, FrameTimer::VERTS);
        UpdateParticlePositionsMulti(0, fluid_attributes.num_particles);
        UpdateParticleColorsMulti(0, fluid_attributes.num_particles);
    }

    {
        FrameTimer::Scope t(timer, FrameTimer::UPLOAD);
        particleMesh.UpdatePositionMeshBuffers(particleVertices);
        particleMesh.UpdateColorMeshBuffers(particleColors);
    }

    // GPU timing: drain earlier work first (untimed), so the timed sync below waits only for the fluid draw
    if (timer.gpuTiming) FrameTimer::GpuSync();
    {
        FrameTimer::Scope t(timer, FrameTimer::FLUID_DRAW);
        if (smoothRendering) DrawFluidSmooth();
        else                 DrawParticles();
        if (timer.gpuTiming) FrameTimer::GpuSync();
    }

    std::copy(begin(fluid_attributes.positions), end(fluid_attributes.positions), begin(fluid_attributes.renderPositions));
    //std::fill(begin(fluid_attributes.debug), end(fluid_attributes.debug), false);
}



void FluidRenderer::setRenderMode(int newMode) {
    renderMode = newMode;
}

int FluidRenderer::getRenderMode() {
    return renderMode;
}

int FluidRenderer::getColorOverlap() {
    return colorOverlap;
}

void FluidRenderer::setColorOverlap(int set) {
    // strength is a tint, applied in float math by the shader, so low values keep full precision
    colorOverlap = (unsigned char)clamp(set, 1, 255);
    blobMaterial.maps[MATERIAL_MAP_DIFFUSE].color = Color{colorOverlap, colorOverlap, colorOverlap, colorOverlap};
}

// Smooth metaball kernel k(r) = (1 - r^2)^power, written to rgb and alpha at full range.
// It reaches exactly zero at the sprite edge, so neighboring blobs merge with smooth necks.
Image FluidRenderer::MakeBlobImage() {
    const int S = 64;
    Image img = GenImageColor(S, S, BLANK);
    Color *px = (Color *)img.data;
    for (int y = 0; y < S; ++y) {
        for (int x = 0; x < S; ++x) {
            const float fx = (x + 0.5f) / S * 2.f - 1.f;
            const float fy = (y + 0.5f) / S * 2.f - 1.f;
            const float r2 = fx * fx + fy * fy;
            const float k = r2 < 1.f ? std::pow(1.f - r2, blobPower) : 0.f;
            const unsigned char v = (unsigned char)std::lround(k * 255.f);
            px[y * S + x] = Color{v, v, v, v};
        }
    }
    return img;
}

// Rebuilds the kernel pixels in place (same size/format, so no new GPU texture is allocated).
void FluidRenderer::RegenerateBlobTexture() {
    Image img = MakeBlobImage();
    UpdateTexture(blobTex, img.data);
    UnloadImage(img);
}

// Field render target. Prefers a half-float color buffer so the accumulated field can exceed 1.0
// (no clipped interiors or color shifts) and weak per-particle contributions aren't rounded away.
// Falls back to the normal 8-bit target if the platform can't render to it.
RenderTexture2D FluidRenderer::MakeFieldTarget(int w, int h) {
    RenderTexture2D rt = LoadRenderTexture(w, h);

    unsigned int fid = rlLoadTexture(NULL, w, h, RL_PIXELFORMAT_UNCOMPRESSED_R16G16B16A16, 1);
    if (fid != 0) {
        rlFramebufferAttach(rt.id, fid, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
        if (rlFramebufferComplete(rt.id)) {
            rlUnloadTexture(rt.texture.id);   // drop the original RGBA8 buffer
            rt.texture.id = fid;
            rt.texture.format = RL_PIXELFORMAT_UNCOMPRESSED_R16G16B16A16;
            floatField = true;
            SetTextureFilter(rt.texture, TEXTURE_FILTER_BILINEAR);
            return rt;
        }
        // not renderable here: reattach the 8-bit buffer and carry on
        rlFramebufferAttach(rt.id, rt.texture.id, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
        rlUnloadTexture(fid);
    }
    floatField = false;
    SetTextureFilter(rt.texture, TEXTURE_FILTER_BILINEAR);
    return rt;
}

void FluidRenderer::UpdateTexelUniform() {
    Vector2 texel = {1.f / fieldRT.texture.width, 1.f / fieldRT.texture.height};
    SetShaderValue(compositeShader, texelLoc, &texel, SHADER_UNIFORM_VEC2);
    // actual texels per screen pixel (the target size is rounded), so shader distances stay in screen pixels
    const float scale = (float)fieldRT.texture.width / std::max(GetScreenWidth(), 1);
    SetShaderValue(compositeShader, fieldScaleLoc, &scale, SHADER_UNIFORM_FLOAT);
}

// Recreates the field render target at a new resolution (scale of the screen size).
void FluidRenderer::ResizeField(float scale) {
    scale = std::min(std::max(scale, 0.1f), 1.f);
    params[P_FIELD_SCALE] = scale;
    if (scale == fieldScale) return;
    fieldScale = scale;
    RecreateField();
}

void FluidRenderer::RecreateField() {
    if (GetScreenWidth() <= 0 || GetScreenHeight() <= 0) return;   // minimized window

    UnloadRenderTexture(fieldRT);
    UnloadRenderTexture(blurRT);
    fieldRT = MakeFieldTarget((int)(GetScreenWidth() * fieldScale), (int)(GetScreenHeight() * fieldScale));
    blurRT  = MakeFieldTarget(fieldRT.texture.width, fieldRT.texture.height);
    UpdateTexelUniform();   // texel size depends on the target size
}

void FluidRenderer::setParam(int id, float v) {
    if (id < 0 || id >= P_COUNT || !std::isfinite(v)) return;
    params[id] = v;

    if (id < P_SHADER_COUNT) {
        if (paramLoc[id] >= 0) SetShaderValue(compositeShader, paramLoc[id], &v, SHADER_UNIFORM_FLOAT);
        return;
    }

    switch (id) {
        case P_FIELD_SCALE:     ResizeField(v); break;
        case P_BLOB_POWER:
            blobPower = std::min(std::max(v, 0.5f), 8.f);
            params[id] = blobPower;
            RegenerateBlobTexture();
            break;
        case P_RESET_RATE:      resetRate = v; break;
        case P_DIFFUSION_RATIO: diffusionRatio = v; break;
        case P_BASE_R: case P_BASE_G: case P_BASE_B: baseColor[id - P_BASE_R] = v; break;
        case P_FOAM_R: case P_FOAM_G: case P_FOAM_B: foamColor[id - P_FOAM_R] = v; break;
        case P_REST_DENSITY:    restDensityMul = v; break;
        case P_BLUR_RADIUS:
            blurRadius = std::min(std::max(v, 0.f), 4.f);
            params[id] = blurRadius;
            break;
        case P_SMOOTH_LAMBDA:
            smoothLambda = std::min(std::max(v, 0.f), 1.f);
            params[id] = smoothLambda;
            break;
        case P_SMOOTH_RADIUS:
            smoothRadiusMul = std::min(std::max(v, 0.25f), 3.f);
            params[id] = smoothRadiusMul;
            break;
        case P_ANISO_STRENGTH:
            anisoStrength = std::min(std::max(v, 0.f), 1.f);
            params[id] = anisoStrength;
            break;
        case P_ANISO_RADIUS:
            anisoRadiusMul = std::min(std::max(v, 0.25f), 3.f);
            params[id] = anisoRadiusMul;
            break;
        case P_ANISO_MAX_RATIO:
            anisoMaxRatio = std::min(std::max(v, 1.f), 10.f);
            params[id] = anisoMaxRatio;
            break;
        case P_ANISO_MIN_NEIGHBORS:
            anisoMinNeighbors = (int)std::lround(std::min(std::max(v, 0.f), 30.f));
            params[id] = (float)anisoMinNeighbors;
            break;
        case P_DROPLET_SIZE:
            dropletSize = std::min(std::max(v, 0.f), 10.f);
            params[id] = dropletSize;
            break;
        case P_INTERIOR_MARGIN:
            interiorMargin = (int)std::lround(std::min(std::max(v, 0.f), 20.f));
            params[id] = (float)interiorMargin;
            break;
        default: break;
    }
}

static_assert(FluidRenderer::P_INTERIOR_MARGIN == 33, "update P_INTERIOR_MARGIN in Controls.tsx");

float FluidRenderer::getParam(int id) const {
    if (id < 0 || id >= P_COUNT) return 0.f;
    return params[id];
}

float FluidRenderer::getRadiusMul() {
    return radiusMul;
}

// Blob size for smooth rendering, as a multiple of the simulation radius.
void FluidRenderer::setRadiusMult(float set) {
    radiusMul = set;
    if (smoothRendering) radius = fluid_attributes.radius * radiusMul;
}

// Switches between the shader surface (true) and plain particle sprites (false).
// Blobs must be much bigger than sprites to overlap and merge, so each mode has its own radius.
void FluidRenderer::setSmoothRendering(bool on) {
    smoothRendering = on;
    radius = on ? fluid_attributes.radius * radiusMul : particleRadius;
}

bool FluidRenderer::getSmoothRendering() const {
    return smoothRendering;
}