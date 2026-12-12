#include "image.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "../thirdparty/stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

bool decodeImageRGBA(const std::vector<uint8_t>& file, int maxSize, std::vector<uint8_t>& rgba, int& w, int& h) {
    int n = 0;
    unsigned char* px = stbi_load_from_memory(file.data(), (int)file.size(), &w, &h, &n, 4);
    if (!px) return false;
    rgba.assign(px, px + (size_t)w * h * 4);
    stbi_image_free(px);
    // Box filter 2x2 down to the size the graphics setting allows.
    while ((w > maxSize || h > maxSize) && w > 1 && h > 1) {
        int nw = w / 2, nh = h / 2;
        std::vector<uint8_t> half((size_t)nw * nh * 4);
        for (int y = 0; y < nh; y++)
            for (int x = 0; x < nw; x++)
                for (int c = 0; c < 4; c++) {
                    const uint8_t* s = &rgba[((size_t)(2 * y) * w + 2 * x) * 4 + c];
                    int sum = s[0] + s[4] + s[(size_t)w * 4] + s[(size_t)w * 4 + 4];
                    half[((size_t)y * nw + x) * 4 + c] = (uint8_t)((sum + 2) / 4);
                }
        rgba.swap(half);
        w = nw;
        h = nh;
    }
    return true;
}
