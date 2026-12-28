/*
 * TownLighting.h, part of VCMI engine
 * License: GNU General Public License v2.0 or later
 */
#pragma once
#include "../TownField.h"
#include <array>

namespace hd2d
{
using TownLightMap = std::vector<std::array<float, 3>>;
TownLightMap lightTown(int type, const std::vector<TownSurface> & layers, int quality, float sun, float bounce, float water);
}
