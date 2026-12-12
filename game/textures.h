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
