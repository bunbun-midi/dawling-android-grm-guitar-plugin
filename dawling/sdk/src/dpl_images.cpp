// DAWLing plugin SDK: a plugin's UI images (PNG, built into the plugin) decoded in the plugin's own
// process; DAWLing gets their pixels and never decodes a file a plugin sent.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the DAWLing Phone authors
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "../third_party/stb/stb_image.h"

#include <cstdint>
#include <cstring>
#include <vector>

namespace dpl {

bool decodePng(const uint8_t* data, size_t n, std::vector<uint8_t>& rgba, int& w, int& h) {
    int comp = 0;
    stbi_uc* p = stbi_load_from_memory(data, (int)n, &w, &h, &comp, 4);
    if (!p) return false;
    rgba.assign(p, p + (size_t)w * h * 4);
    stbi_image_free(p);
    // a transparent pixel takes its opaque neighbours' colour: a scaled image's edges don't darken
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<uint8_t> src = rgba;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                uint8_t* q = &rgba[((size_t)y * w + x) * 4];
                if (q[3] != 0) continue;
                int sum[3] = {0, 0, 0}, k = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int xx = x + dx, yy = y + dy;
                        if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                        const uint8_t* o = &src[((size_t)yy * w + xx) * 4];
                        if (o[3] == 0 && !(o[0] | o[1] | o[2])) continue;
                        for (int c = 0; c < 3; ++c) sum[c] += o[c];
                        ++k;
                    }
                if (k) for (int c = 0; c < 3; ++c) q[c] = (uint8_t)(sum[c] / k);
            }
    }
    return true;
}

} // namespace dpl
