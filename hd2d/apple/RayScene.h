/*
 * RayScene.h, part of VCMI engine
 * License: GNU General Public License v2.0 or later
 */
#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <vector>

namespace hd
{
struct TraceVertex
{
	float x, y, z;
	uint32_t tint;
};
static_assert(sizeof(TraceVertex) == 16);
struct TraceFrame
{
	std::array<float, 4> sun; // View direction and strength
	std::array<float, 4> eye; // Focal length, jitter index, light count, mode
	std::array<std::array<float, 4>, 48> lights; // View positions and radii
	std::array<float, 4> sunColor; // RGB and angular radius
	std::array<float, 4> rays; // Direction toward the sun from p: xyz + w * p
	std::array<float, 4> up;
	std::array<float, 4> skyHorizon;
	std::array<float, 4> skyZenith;
	std::array<float, 4> trace; // AO radius, bounce reach, reflection reach, temporal weight
	std::array<uint32_t, 4> controls; // Effects, shadow rays, AO rays, GI rays
	std::array<float, 4> camera;
	std::array<float, 4> previous;
	std::array<float, 4> eyeDelta;
	bool battle;
	uint32_t motion;
	uint32_t frameIndex;
};
static_assert(offsetof(TraceFrame, battle) == 960);
struct TraceResult
{
	uint32_t texture = 0; // Diffuse bounce, RGB; ambient occlusion, alpha
	uint32_t masks = 0; // Sun visibility, point visibility, depth, point light index
	uint32_t reflection = 0; // Reflected radiance, RGB; hit weight, alpha
};
extern std::vector<TraceVertex> castleTriangles;
bool traceSupported();
TraceResult traceScene(const TraceFrame & frame, const std::vector<TraceVertex> & vertices, uint32_t depth, uint32_t normal, uint32_t color);
}
