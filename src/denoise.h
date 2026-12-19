#pragma once

#include "viewport.h"

bool denoiseHdr(const std::filesystem::path& directory, ImageSize size,
                   std::vector<ViewportPixel>& pixels);
