#include "box3d_renderer.hpp"
#include "box3d_shbin.h"
#include "romm3ds/core_manifest.hpp"
#include <citro2d.h>
#include <cmath>
#include <cstring>

namespace romm3ds {

Box3DRenderer::Box3DRenderer() = default;

Box3DRenderer::~Box3DRenderer() {
    shutdown();
}

bool Box3DRenderer::init() {
    if (ready_) return true;

    dvlb_ = DVLB_ParseFile(const_cast<u32*>(reinterpret_cast<const u32*>(box3d_shbin)), box3d_shbin_size);
    if (!dvlb_) return false;

    shaderProgramInit(&program_);
    shaderProgramSetVsh(&program_, &dvlb_->DVLE[0]);

    uLocProj_      = shaderInstanceGetUniformLocation(program_.vertexShader, "projection");
    uLocModelView_ = shaderInstanceGetUniformLocation(program_.vertexShader, "modelView");
    uLocLightDir_  = shaderInstanceGetUniformLocation(program_.vertexShader, "lightDir");
    uLocAmbient_     = shaderInstanceGetUniformLocation(program_.vertexShader, "ambientColor");
    uLocDiffuse_     = shaderInstanceGetUniformLocation(program_.vertexShader, "diffuseColor");
    uLocUvTransform_ = shaderInstanceGetUniformLocation(program_.vertexShader, "uvTransform");

    AttrInfo_Init(&attrInfo_);
    AttrInfo_AddLoader(&attrInfo_, 0, GPU_FLOAT, 3); // v0: position
    AttrInfo_AddLoader(&attrInfo_, 1, GPU_FLOAT, 2); // v1: texcoord
    AttrInfo_AddLoader(&attrInfo_, 2, GPU_FLOAT, 3); // v2: normal

    vbo_ = static_cast<Box3DVertex*>(linearAlloc(48 * sizeof(Box3DVertex)));
    if (!vbo_) {
        shutdown();
        return false;
    }

    buildUnitBoxGeometry();
    BufInfo_Init(&bufInfo_);
    BufInfo_Add(&bufInfo_, vbo_, sizeof(Box3DVertex), 3, 0x210);
    ready_ = true;
    return true;
}

void Box3DRenderer::shutdown() {
    if (vbo_) {
        linearFree(vbo_);
        vbo_ = nullptr;
    }
    if (ready_) {
        shaderProgramFree(&program_);
        ready_ = false;
    }
    if (dvlb_) {
        DVLB_Free(dvlb_);
        dvlb_ = nullptr;
    }
}

void Box3DRenderer::buildUnitBoxGeometry() {
    // Unit cube [-0.5..+0.5] with 8 face slices (6 verts each = 48 verts):
    // Face 0 (0..5):   Front (+Z)
    // Face 1 (6..11):  Back (-Z)
    // Face 2 (12..17): Left Spine (-X) — portrait UVs
    // Face 3 (18..23): Right Edge (+X) — portrait UVs
    // Face 4 (24..29): Top (+Y)
    // Face 5 (30..35): Bottom (-Y)
    // Face 6 (36..41): Left Spine (-X) — 90° CW rotated UVs for landscape side scans (e.g. N64 680x95)
    // Face 7 (42..47): Right Edge (+X) — 90° CW rotated UVs for landscape side scans
    static const Box3DVertex kCube[48] = {
        // Front (+Z) — UV (0,1) top-left .. (1,0) bottom-right matching swizzleRgbaToPica
        {-0.5f, -0.5f,  0.5f,  0.0f, 0.0f,  0.0f,  0.0f,  1.0f},
        { 0.5f, -0.5f,  0.5f,  1.0f, 0.0f,  0.0f,  0.0f,  1.0f},
        { 0.5f,  0.5f,  0.5f,  1.0f, 1.0f,  0.0f,  0.0f,  1.0f},
        { 0.5f,  0.5f,  0.5f,  1.0f, 1.0f,  0.0f,  0.0f,  1.0f},
        {-0.5f,  0.5f,  0.5f,  0.0f, 1.0f,  0.0f,  0.0f,  1.0f},
        {-0.5f, -0.5f,  0.5f,  0.0f, 0.0f,  0.0f,  0.0f,  1.0f},

        // Back (-Z)
        { 0.5f, -0.5f, -0.5f,  0.0f, 0.0f,  0.0f,  0.0f, -1.0f},
        {-0.5f, -0.5f, -0.5f,  1.0f, 0.0f,  0.0f,  0.0f, -1.0f},
        {-0.5f,  0.5f, -0.5f,  1.0f, 1.0f,  0.0f,  0.0f, -1.0f},
        {-0.5f,  0.5f, -0.5f,  1.0f, 1.0f,  0.0f,  0.0f, -1.0f},
        { 0.5f,  0.5f, -0.5f,  0.0f, 1.0f,  0.0f,  0.0f, -1.0f},
        { 0.5f, -0.5f, -0.5f,  0.0f, 0.0f,  0.0f,  0.0f, -1.0f},

        // Left Spine (-X) — standard portrait UVs
        {-0.5f, -0.5f, -0.5f,  0.0f, 0.0f, -1.0f,  0.0f,  0.0f},
        {-0.5f, -0.5f,  0.5f,  1.0f, 0.0f, -1.0f,  0.0f,  0.0f},
        {-0.5f,  0.5f,  0.5f,  1.0f, 1.0f, -1.0f,  0.0f,  0.0f},
        {-0.5f,  0.5f,  0.5f,  1.0f, 1.0f, -1.0f,  0.0f,  0.0f},
        {-0.5f,  0.5f, -0.5f,  0.0f, 1.0f, -1.0f,  0.0f,  0.0f},
        {-0.5f, -0.5f, -0.5f,  0.0f, 0.0f, -1.0f,  0.0f,  0.0f},

        // Right Opening Edge (+X) — standard portrait UVs
        { 0.5f, -0.5f,  0.5f,  0.0f, 0.0f,  1.0f,  0.0f,  0.0f},
        { 0.5f, -0.5f, -0.5f,  1.0f, 0.0f,  1.0f,  0.0f,  0.0f},
        { 0.5f,  0.5f, -0.5f,  1.0f, 1.0f,  1.0f,  0.0f,  0.0f},
        { 0.5f,  0.5f, -0.5f,  1.0f, 1.0f,  1.0f,  0.0f,  0.0f},
        { 0.5f,  0.5f,  0.5f,  0.0f, 1.0f,  1.0f,  0.0f,  0.0f},
        { 0.5f, -0.5f,  0.5f,  0.0f, 0.0f,  1.0f,  0.0f,  0.0f},

        // Top (+Y)
        {-0.5f,  0.5f,  0.5f,  0.0f, 0.0f,  0.0f,  1.0f,  0.0f},
        { 0.5f,  0.5f,  0.5f,  1.0f, 0.0f,  0.0f,  1.0f,  0.0f},
        { 0.5f,  0.5f, -0.5f,  1.0f, 1.0f,  0.0f,  1.0f,  0.0f},
        { 0.5f,  0.5f, -0.5f,  1.0f, 1.0f,  0.0f,  1.0f,  0.0f},
        {-0.5f,  0.5f, -0.5f,  0.0f, 1.0f,  0.0f,  1.0f,  0.0f},
        {-0.5f,  0.5f,  0.5f,  0.0f, 0.0f,  0.0f,  1.0f,  0.0f},

        // Bottom (-Y)
        {-0.5f, -0.5f, -0.5f,  0.0f, 0.0f,  0.0f, -1.0f,  0.0f},
        { 0.5f, -0.5f, -0.5f,  1.0f, 0.0f,  0.0f, -1.0f,  0.0f},
        { 0.5f, -0.5f,  0.5f,  1.0f, 1.0f,  0.0f, -1.0f,  0.0f},
        { 0.5f, -0.5f,  0.5f,  1.0f, 1.0f,  0.0f, -1.0f,  0.0f},
        {-0.5f, -0.5f,  0.5f,  0.0f, 1.0f,  0.0f, -1.0f,  0.0f},
        {-0.5f, -0.5f, -0.5f,  0.0f, 0.0f,  0.0f, -1.0f,  0.0f},

        // Left Spine (-X) — 90° CW rotated UVs (reads top-to-bottom for landscape spine scans)
        {-0.5f, -0.5f, -0.5f,  1.0f, 0.0f, -1.0f,  0.0f,  0.0f},
        {-0.5f, -0.5f,  0.5f,  1.0f, 1.0f, -1.0f,  0.0f,  0.0f},
        {-0.5f,  0.5f,  0.5f,  0.0f, 1.0f, -1.0f,  0.0f,  0.0f},
        {-0.5f,  0.5f,  0.5f,  0.0f, 1.0f, -1.0f,  0.0f,  0.0f},
        {-0.5f,  0.5f, -0.5f,  0.0f, 0.0f, -1.0f,  0.0f,  0.0f},
        {-0.5f, -0.5f, -0.5f,  1.0f, 0.0f, -1.0f,  0.0f,  0.0f},

        // Right Side (+X) — 90° CW rotated UVs (reads top-to-bottom for landscape spine scans)
        { 0.5f, -0.5f,  0.5f,  1.0f, 0.0f,  1.0f,  0.0f,  0.0f},
        { 0.5f, -0.5f, -0.5f,  1.0f, 1.0f,  1.0f,  0.0f,  0.0f},
        { 0.5f,  0.5f, -0.5f,  0.0f, 1.0f,  1.0f,  0.0f,  0.0f},
        { 0.5f,  0.5f, -0.5f,  0.0f, 1.0f,  1.0f,  0.0f,  0.0f},
        { 0.5f,  0.5f,  0.5f,  0.0f, 0.0f,  1.0f,  0.0f,  0.0f},
        { 0.5f, -0.5f,  0.5f,  1.0f, 0.0f,  1.0f,  0.0f,  0.0f},
    };
    std::memcpy(vbo_, kCube, sizeof(kCube));
    GSPGPU_FlushDataCache(vbo_, sizeof(kCube));
}

void Box3DRenderer::beginPass(C3D_RenderTarget* target, float iod, float screenAspect) {
    if (!ready_) return;

    if (target) {
        C3D_FrameDrawOn(target);
    }

    C3D_BindProgram(&program_);
    C3D_SetAttrInfo(&attrInfo_);
    C3D_SetBufInfo(&bufInfo_);
    C3D_LightEnvBind(nullptr);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_DepthMap(true, -1.0f, 0.0f);
    C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
    C3D_CullFace(GPU_CULL_BACK_CCW);

    // Asymmetric stereo perspective frustum tilted for the 3DS physical 240x400 rotated framebuffer!
    // Focal plane at 2.35 puts the hero 3D game case cleanly at the physical screen plane so the front
    // cover pops gently forward and the spine/neighbors recede cleanly with zero double vision.
    Mtx_PerspStereoTilt(&projMtx_, C3D_AngleFromDegrees(42.0f), screenAspect, 0.05f, 100.0f, iod, 2.35f, false);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLocProj_, &projMtx_);

    // Soft studio key light from upper-right-front
    C3D_FVUnifSet(GPU_VERTEX_SHADER, uLocLightDir_, 0.35f, 0.45f, 0.82f, 0.0f);

    // Configure TexEnv0 = Texture0 * PrimaryColor (lit & tinted!) and clear stages 1..5
    C3D_TexEnv* env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, static_cast<GPU_TEVSRC>(0));
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
    for (int i = 1; i < 6; ++i) {
        C3D_TexEnvInit(C3D_GetTexEnv(i));
    }
}

void Box3DRenderer::drawBox(
    const Box3DRenderParams& params,
    TextureCache3DS& texCache
) {
    if (!ready_) return;

    const CachedTexture& whiteTex    = texCache.whiteTexture();
    const CachedTexture& platSpine   = texCache.platformSpineTexture(params.platformSlug);
    const CachedTexture& platBack    = texCache.platformBackTexture(params.platformSlug);
    const CachedTexture& platEdge    = texCache.platformEdgeTexture(params.platformSlug);

    BoxDimensions dims = boxDimensionsForPlatform(params.platformSlug);
    C3D_Mtx mv;
    Mtx_Identity(&mv);
    Mtx_Translate(&mv, params.posX, params.posY, params.posZ, true);
    Mtx_RotateX(&mv, params.rotX, true);
    Mtx_RotateY(&mv, params.rotY, true);
    Mtx_Scale(&mv, dims.width * params.scale, dims.height * params.scale, dims.depth * params.scale);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLocModelView_, &mv);

    // Helper to adjust UV crop dynamically for non-power-of-two textures on front/back/side
    auto drawTexturedFace = [&](int startVert, const CachedTexture* tex, ColorRGBA tint, bool hasArt) {
        const CachedTexture& useTex = (hasArt && tex && tex->valid) ? *tex : whiteTex;
        C3D_TexBind(0, const_cast<C3D_Tex*>(&useTex.tex));

        float r = tint.r / 255.0f;
        float g = tint.g / 255.0f;
        float b = tint.b / 255.0f;
        C3D_FVUnifSet(GPU_VERTEX_SHADER, uLocAmbient_, r * 0.45f, g * 0.45f, b * 0.45f, 1.0f);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, uLocDiffuse_, r * 0.65f, g * 0.65f, b * 0.65f, 1.0f);

        // Apply UV sub-rect crop via GPU uniform (safe across arbitrary draws per frame)
        if (hasArt && tex && tex->valid && (tex->width != tex->texWidth || tex->height != tex->texHeight)) {
            float uScale = static_cast<float>(tex->width) / static_cast<float>(tex->texWidth);
            float vScale = static_cast<float>(tex->height) / static_cast<float>(tex->texHeight);
            float vOffset = 1.0f - vScale;
            C3D_FVUnifSet(GPU_VERTEX_SHADER, uLocUvTransform_, uScale, vScale, 0.0f, vOffset);
        } else {
            C3D_FVUnifSet(GPU_VERTEX_SHADER, uLocUvTransform_, 1.0f, 1.0f, 0.0f, 0.0f);
        }

        C3D_DrawArrays(GPU_TRIANGLES, startVert, 6);
    };

    const CachedTexture* front = (params.frontTex && params.frontTex->valid)
        ? params.frontTex
        : &texCache.platformFrontTexture(params.platformSlug);
    const ColorRGBA white(255, 255, 255, 255);
    const std::string canon = CoreManifest::canonicalSystemSlug(params.platformSlug);
    const bool isColorTopBottomBox = (canon == "gb" || canon == "gbc" || canon == "gba" || canon == "nes" ||
                                      canon == "gamegear" || canon == "dos" || canon == "atari2600" ||
                                      canon == "atari7800" || canon == "lynx" ||
                                      canon == "neo-geo-pocket" || canon == "neo-geo-pocket-color" ||
                                      canon == "wonderswan" || canon == "wonderswan-color");
    const bool isDualSideBox = (canon == "n64" || canon == "snes" || canon == "sega32" || isColorTopBottomBox);
    const bool hasRealSide = (params.sideTex && params.sideTex->valid);
    // LaunchBox/ScreenScraper store N64/SNES horizontal box spines as landscape strips (e.g. 680x95);
    // rotate UVs 90° CW on vertical sides so text reads crisply top-to-bottom instead of stretching 20x!
    const bool sideIsLandscape = hasRealSide && (params.sideTex->width * 10 > params.sideTex->height * 13);
    const int leftSideVert  = sideIsLandscape ? 36 : 12;
    const int rightSideVert = sideIsLandscape ? 42 : 18;
    // Prefer the side art's primary color (most consistent cardboard hue!), falling back to front art color
    const bool hasPrimaryTint =
        (hasRealSide && params.sideTex->hasPrimaryColor) ||
        (params.frontTex && params.frontTex->valid && params.frontTex->hasPrimaryColor);
    const ColorRGBA boxPrimary = (hasRealSide && params.sideTex->hasPrimaryColor)
        ? params.sideTex->primaryColor
        : ((params.frontTex && params.frontTex->valid && params.frontTex->hasPrimaryColor)
               ? params.frontTex->primaryColor
               : spineColorForPlatform(params.platformSlug));

    // Face 0: Front Cover
    drawTexturedFace(0, front, white, true);

    // Face 1: Back Cover (real RomM box2d_back if available, else platform-styled molded case back!)
    if (params.backTex && params.backTex->valid) {
        drawTexturedFace(6, params.backTex, white, true);
    } else {
        drawTexturedFace(6, &platBack, white, true);
    }

    // Face 2: Left Side / Spine (real RomM box2d_side if available, else platform-branded spine!)
    if (hasRealSide) {
        drawTexturedFace(leftSideVert, params.sideTex, white, true);
    } else if (isColorTopBottomBox && hasPrimaryTint) {
        drawTexturedFace(12, &whiteTex, boxPrimary, false);
    } else {
        drawTexturedFace(12, &platSpine, white, true);
    }

    // Face 3: Right Side (cardboard boxes like N64/SNES/NES/GB/GBC/GBA duplicate side art on BOTH sides!)
    if (isDualSideBox) {
        if (hasRealSide) {
            drawTexturedFace(rightSideVert, params.sideTex, white, true);
        } else if (isColorTopBottomBox && hasPrimaryTint) {
            drawTexturedFace(18, &whiteTex, boxPrimary, false);
        } else {
            drawTexturedFace(18, &platSpine, white, true);
        }
    } else {
        drawTexturedFace(18, &platEdge, white, true);
    }

    // Faces 4 & 5: Top & Bottom
    // - Horizontal cardboard boxes (N64/SNES) with landscape side strips show that strip cleanly on Top & Bottom too!
    // - GB/GBC/GBA/NES cardboard boxes color-match the side/front primary color.
    if (sideIsLandscape && (canon == "n64" || canon == "snes")) {
        drawTexturedFace(24, params.sideTex, white, true);
        drawTexturedFace(30, params.sideTex, white, true);
    } else if (isColorTopBottomBox) {
        drawTexturedFace(24, &whiteTex, boxPrimary, false);
        drawTexturedFace(30, &whiteTex, boxPrimary, false);
    } else {
        drawTexturedFace(24, &platEdge, white, true);
        drawTexturedFace(30, &platEdge, white, true);
    }
}

void Box3DRenderer::endPass(C3D_RenderTarget* target) {
    if (!ready_) return;
    // Restore full citro2d PICA200 state + ortho projection cleanly for subsequent 2D HUD overlays
    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    C3D_AlphaTest(true, GPU_GREATER, 0);
    C2D_Prepare();
    if (target) {
        C2D_SceneTarget(target);
    }
}

} // namespace romm3ds
