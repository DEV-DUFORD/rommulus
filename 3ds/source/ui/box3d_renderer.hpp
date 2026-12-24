#pragma once

#include "texture_cache.hpp"
#include "romm3ds/romm_theme.hpp"
#include <3ds.h>
#include <citro3d.h>
#include <string>

namespace romm3ds {

struct Box3DVertex {
    float x, y, z;
    float u, v;
    float nx, ny, nz;
};

struct Box3DRenderParams {
    float posX = 0.0f;
    float posY = 0.0f;
    float posZ = -2.4f;
    float rotX = 0.06f;
    float rotY = 0.35f;
    float scale = 1.0f;
    std::string platformSlug;
    const CachedTexture* frontTex = nullptr;
    const CachedTexture* backTex = nullptr;
    const CachedTexture* sideTex = nullptr;
    ColorRGBA fallbackBackColor = ColorRGBA::fromHex(0x102427);
};

// Hardware PICA200 stereoscopic 3D game case renderer using citro3d + box3d.v.pica.
// Renders left/right eye perspective views driven by osGet3DSliderState()!
class Box3DRenderer {
public:
    Box3DRenderer();
    ~Box3DRenderer();

    bool init();
    void shutdown();

    // Begin 3D pass on the active top-screen C3D_RenderTarget (`iod` = +/- slider/3.0f, 0 for 2D)
    void beginPass(C3D_RenderTarget* target, float iod, float screenAspect = 400.0f / 240.0f);

    // Draw one interactive 3D retail game box (front art, back art, console spine, plastic edges)
    void drawBox(const Box3DRenderParams& params, TextureCache3DS& texCache);

    // Restore citro2d shader, projection, depth/alpha tests, and TexEnv state cleanly after 3D pass
    void endPass(C3D_RenderTarget* target);

private:
    void buildUnitBoxGeometry();

    DVLB_s* dvlb_ = nullptr;
    shaderProgram_s program_{};
    int uLocProj_ = -1;
    int uLocModelView_ = -1;
    int uLocLightDir_ = -1;
    int uLocAmbient_ = -1;
    int uLocDiffuse_ = -1;
    int uLocUvTransform_ = -1;

    C3D_AttrInfo attrInfo_{};
    C3D_BufInfo bufInfo_{};
    Box3DVertex* vbo_ = nullptr; // 36 vertices (6 faces * 2 triangles * 3 verts) in linear memory
    C3D_Mtx projMtx_{};
    bool ready_ = false;
};

} // namespace romm3ds
