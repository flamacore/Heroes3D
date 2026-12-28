/*
 * TownCamera.h, part of VCMI engine
 * Adapted from flamacore's town_view, town_spot, town_camera and camera_project.
 * See hd2d/flamacore/LICENSE. VCMI is GPL v2.0 or later.
 */
#pragma once

#include <array>
#include "../../hd2d/TownField.h"
#include <cmath>

namespace hd2d
{
class TownCamera
{
	// The rectangular viewport in VCMI ends where the town panel begins.
	static constexpr float F = 858.f;
	static constexpr float D = 1.3f * F;
	float center, row, si, co, a, b, s, c;

public:
	using Pixel = std::array<float, 2>;

	TownCamera(int width, int height, float horizontal, float vertical):
		center(width * .5f), row(height * .5f)
	{
		const float pitch = std::atan((row + 200.f) / F);
		si = std::sin(pitch);
		co = std::cos(pitch);
		const float yaw = -.052f * .5f * horizontal;
		a = std::cos(yaw);
		b = std::sin(yaw);
		// A centred mouse and no idle sway reproduce the original artwork.
		s = std::sin(pitch - .012f * .5f * vertical);
		c = std::cos(pitch - .012f * .5f * vertical);
	}

	Pixel project(float x, float y, float depth) const
	{
		const float dx = (x - center) * depth;
		const float up = (row - y) * depth;
		const float dy = co * (D - F * depth) - si * up;
		const float dz = si * (D - F * depth) + co * up;
		const float X = a * dx + b * dy;
		const float Y = a * dy - b * dx;
		const float k = F / (D - c * Y - s * dz);
		return {center + X * k, row - (c * dz - s * Y) * k};
	}

	Pixel unproject(float x, float y, float depth) const
	{
		const float u = (x - center) / F;
		const float v = (row - y) / F;
		const float k = co * a * c + si * s;
		const float t = (F * depth + D * (k - 1)) / (k - co * b * u + (co * a * s - si * c) * v);
		const float Y = c * (D - t) - s * v * t;
		const float dz = s * (D - t) + c * v * t;
		const float dy = b * u * t + a * Y;
		return {center + (a * u * t - b * Y) / depth, row - (co * dz - si * dy) / depth};
	}

	Pixel pick(float x, float y, const TownSurface & layer) const
	{
		float depth = layer.at(layer.x + layer.w / 2, layer.y + layer.h * 2 / 3);
		Pixel xy{};
		for(int pass = 0; pass < 4; ++pass)
		{
			xy = unproject(x, y, depth);
			depth = layer.at(xy[0], xy[1]);
		}
		return xy;
	}
};
}
