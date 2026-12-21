#pragma once

#include <minikit/painter.h>

namespace mk {

// The icon drawn at a pixel size (symbols in white, to be used as a mask); the
// image is empty when the icon does not exist.  Cached.
Image iconImage(const Icon& icon, int width, int height);
const gfx_svg* iconVector(const Icon& icon);

}  // namespace mk
