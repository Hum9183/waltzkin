#pragma once

#include "viewport.h"

bool denoiseBeauty(const std::filesystem::path& directory, ImageSize size,
                   std::vector<ViewportPixel>& pixels);
