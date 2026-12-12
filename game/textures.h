#pragma once
// Procedural textures (RGBA8, sRGB). Generated at start-up: no external files.
#include <cstdint>
#include <vector>

struct TextureImage {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};

TextureImage makeRoadTexture();      // asphalt; u = across the road (edge lines baked in), v = along
TextureImage makeAsphaltTexture();   // plain asphalt for pit lane / paddock
TextureImage makeGrassTexture();
TextureImage makeGravelTexture();
TextureImage makeConcreteTexture();

// Night city (city_textures.cpp). Facades, shop fronts, signs and billboards are
// meant for texture mode 3: their bright parts (windows, neon) glow.
struct Vec3;
TextureImage makeStreetTexture();     // 16 x 16 m: u across (lane markings), v along
TextureImage makeSidewalkTexture();   // 4 m paving slabs
TextureImage makeRoofTexture();
TextureImage makeFacadeTexture(int style, uint32_t seed);  // 24 x 28 m: 8 x 8 windows
TextureImage makeStorefrontTexture(); // 16 x 4.5 m of shop windows
TextureImage makeSignAtlas();         // 2 x 8 neon signs
TextureImage makeBillboardTexture();  // 2 x 2 adverts
Vec3 signColor(int index);            // tube colour of a sign in the atlas
