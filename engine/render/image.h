#pragma once
// Image files (JPEG / PNG) decoded to RGBA8 with stb_image, halved until they fit maxSize.
#include <cstdint>
#include <vector>

bool decodeImageRGBA(const std::vector<uint8_t>& file, int maxSize, std::vector<uint8_t>& rgba, int& w, int& h);
