/*
 * TownLighting.mm, part of VCMI engine
 * Based on flamacore's build_rt_town and sun presets, see ../flamacore/LICENSE.
 * License: GNU General Public License v2.0 or later
 */
#include "TownLighting.h"
#include "RayLighting.h"
#include "RayScene.h"
#include "../hd.h"
#include <algorithm>
#include <cmath>
#import <Metal/Metal.h>

namespace hd2d
{
namespace
{
constexpr int W = 800;
constexpr int H = 374;
constexpr float focal = 858.f;
using Pixel = std::array<float, 4>;
using Vertex = hd::TraceVertex;

struct Sun
{
	float azimuth, elevation, power;
};

constexpr Sun lights[] = {
	{226, 44, 1}, {214, 54, 1}, {214, 40, 1}, {338, 17, .75f},
	{222, 52, .8f}, {200, 62, .40f}, {218, 42, 1}, {214, 58, 1},
	{222, 44, 1}, {352, 16, 1}, {138, 46, 1}, {24, 40, .8f}
};

struct View
{
	std::vector<Vertex> triangles;
	std::vector<std::array<float, 2>> depth;
	std::vector<Pixel> normals;
	std::vector<uint32_t> albedo;
	hd::TraceFrame frame{};

	View(int type, const std::vector<TownSurface> & layers, int quality):
		depth(W * H), normals(W * H), albedo(W * H)
	{
		const float pitch = std::atan(387.f / focal);
		const float s = std::sin(pitch), c = std::cos(pitch);
		const auto & sun = lights[type];
		const float a = sun.azimuth / 57.29578f, e = sun.elevation / 57.29578f;
		const float x = std::sin(a) * std::cos(e), y = -std::cos(a) * std::cos(e), z = std::sin(e);
		frame.sun = {x, -y * s + z * c, -y * c - z * s, sun.power};
		frame.rays = {frame.sun[0], frame.sun[1], frame.sun[2], 0};
		frame.up = {0, c, -s, 0};
		frame.eye = {focal, 0, 0, float(quality)};
		frame.sunColor = {1, .91f, .78f, .016f};
		frame.skyHorizon = {.65f, .71f, .76f, 0};
		frame.skyZenith = {.29f, .48f, .72f, 1};
		frame.trace = {90, 300, 2400, 0};
		frame.controls = {15, 4, 2, unsigned(quality)};
		for(size_t i = 0; i < layers.size(); ++i)
		{
			const auto & layer = layers[i];
			if(layer.soft == 2)
				continue;
			for(int v = 0; v < layer.h; ++v)
				for(int u = 0; u < layer.w; ++u)
				{
					const int px = layer.x + u, py = layer.y + v;
					const int j = v * layer.w + u;
					if(px < 0 || py < 0 || px >= W || py >= H || layer.alpha[j] < 128 || (!i && layer.sky[j] > 127))
						continue;
					if(layer.soft == 1 && layers.front().sky[py * W + px] > 127)
						continue;
					const int k = (H - 1 - py) * W + px;
					const bool wet = !i && layer.water[j] > 127;
					depth[k] = {layer.depth[j] * focal, i ? 3.f : wet ? 4.f : 1.f};
					normals[k] = i ? Pixel{0, 0, -1, 0} : frame.up;
					albedo[k] = layer.colors.empty() ? 0xff808080 : layer.colors[j];
				}
			add(layer, i == 0);
		}
	}

	void add(const TownSurface & l, bool ground)
	{
		const int nx = ground ? W / 16 : std::clamp(l.w / 14, 1, 40);
		const int ny = ground ? (H + 15) / 16 : std::clamp(l.h / 14, 1, 40);
		for(int side = 0; side <= int(!ground); ++side)
		{
			auto point = [&](int x, int y)
			{
				const float u = l.x + float(l.w * x) / nx;
				const float v = l.y + float(l.h * y) / ny;
				const float d = l.at(u, v) + side * l.thickness / focal;
				const int index = std::min(l.h - 1, l.h * y / ny) * l.w + std::min(l.w - 1, l.w * x / nx);
				const auto pixel = l.colors.empty() ? 0xff808080u : l.colors[index];
				const auto tint = (pixel & 0xff) << 16 | (pixel & 0xff00) | ((pixel >> 16) & 0xff);
				return Vertex{(u - 400) * d, (187 - v) * d, focal * d, tint};
			};
			for(int y = 0; y < ny; ++y)
				for(int x = 0; x < nx; ++x)
				{
					const int k = (l.h * (2 * y + 1) / (2 * ny)) * l.w + l.w * (2 * x + 1) / (2 * nx);
					if(ground ? l.sky[k] > 127 : l.alpha[k] < 128)
						continue;
					const auto a = point(x, y), b = point(x + 1, y), c = point(x + 1, y + 1), d = point(x, y + 1);
					if(ground && std::max({a.z, b.z, c.z, d.z}) > 1.25f * std::min({a.z, b.z, c.z, d.z}))
						continue;
					triangles.insert(triangles.end(), {a, b, c, a, c, d});
				}
		}
	}
};

TownLightMap render(id<MTLDevice> device, const View & view, float sun, float bounce, float water) API_AVAILABLE(macos(11.0))
{
	// Towns use a separate queue so opening one never changes a map frame in flight.
	static id<MTLComputePipelineState> pipeline;
	if(!pipeline)
	{
		NSError * error = nil;
		MTLCompileOptions * options = [MTLCompileOptions new];
		options.languageVersion = MTLLanguageVersion2_3;
		id<MTLLibrary> lib = [device newLibraryWithSource:[NSString stringWithUTF8String:hd::lightingKernel] options:options error:&error];
		id<MTLFunction> kernel = [lib newFunctionWithName:@"illuminate"];
		if(kernel)
			pipeline = [device newComputePipelineStateWithFunction:kernel error:&error];
		if(!pipeline)
		{
			hd::hdlog("Metal town lighting unavailable: %s", error.localizedDescription.UTF8String);
			return {};
		}
	}
	auto queue = [device newCommandQueue];
	auto cmd = [queue commandBuffer];
	auto mesh = [device newBufferWithBytes:view.triangles.data() length:view.triangles.size() * sizeof(Vertex) options:MTLResourceStorageModeShared];
	if(!cmd || !mesh)
		return {};
	auto * geometry = [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
	geometry.vertexBuffer = mesh;
	geometry.vertexStride = sizeof(Vertex);
	geometry.triangleCount = view.triangles.size() / 3;
	geometry.opaque = YES;
	auto * desc = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
	desc.geometryDescriptors = @[geometry];
	const auto sizes = [device accelerationStructureSizesWithDescriptor:desc];
	auto scene = [device newAccelerationStructureWithSize:sizes.accelerationStructureSize];
	auto scratch = [device newBufferWithLength:sizes.buildScratchBufferSize options:MTLResourceStorageModePrivate];
	if(!scene || !scratch)
		return {};
	auto build = [cmd accelerationStructureCommandEncoder];
	if(!build)
		return {};
	[build buildAccelerationStructure:scene descriptor:desc scratchBuffer:scratch scratchBufferOffset:0];
	[build endEncoding];

	id<MTLTexture> images[6];
	for(int i = 0; i < 6; ++i)
	{
		const auto format = i == 0 ? MTLPixelFormatRG32Float : i == 2 ? MTLPixelFormatRGBA8Unorm : MTLPixelFormatRGBA32Float;
		auto * d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:W height:H mipmapped:NO];
		d.usage = i < 3 ? MTLTextureUsageShaderRead : MTLTextureUsageShaderWrite;
		d.storageMode = MTLStorageModeShared;
		images[i] = [device newTextureWithDescriptor:d];
		if(!images[i])
			return {};
	}
	const auto region = MTLRegionMake2D(0, 0, W, H);
	[images[0] replaceRegion:region mipmapLevel:0 withBytes:view.depth.data() bytesPerRow:W * sizeof(view.depth[0])];
	[images[1] replaceRegion:region mipmapLevel:0 withBytes:view.normals.data() bytesPerRow:W * sizeof(Pixel)];
	[images[2] replaceRegion:region mipmapLevel:0 withBytes:view.albedo.data() bytesPerRow:W * sizeof(uint32_t)];
	auto encoder = [cmd computeCommandEncoder];
	if(!encoder)
		return {};
	[encoder setComputePipelineState:pipeline];
	[encoder setAccelerationStructure:scene atBufferIndex:0];
	[encoder setBytes:&view.frame length:offsetof(hd::TraceFrame, battle) atIndex:1];
	[encoder setBuffer:mesh offset:0 atIndex:2];
	for(int i = 0; i < 6; ++i)
		[encoder setTexture:images[i] atIndex:i];
	// The town is lit once, with the shared kernel and history disabled.
	for(int i = 6; i < 10; ++i)
		[encoder setTexture:images[0] atIndex:i];
	[encoder dispatchThreadgroups:MTLSizeMake((W + 7) / 8, (H + 7) / 8, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
	[encoder endEncoding];
	[cmd commit];
	[cmd waitUntilCompleted];
	if(cmd.status != MTLCommandBufferStatusCompleted)
	{
		hd::hdlog("Metal town render failed: %s", cmd.error.localizedDescription.UTF8String);
		return {};
	}
	hd::hdlog("Metal ray tracing completed (town): %dx%d, %zu triangles", W, H, view.triangles.size() / 3);
	std::vector<Pixel> gi(W * H), mask(W * H), mirror(W * H);
	[images[3] getBytes:gi.data() bytesPerRow:W * sizeof(Pixel) fromRegion:region mipmapLevel:0];
	[images[4] getBytes:mask.data() bytesPerRow:W * sizeof(Pixel) fromRegion:region mipmapLevel:0];
	[images[5] getBytes:mirror.data() bytesPerRow:W * sizeof(Pixel) fromRegion:region mipmapLevel:0];
	TownLightMap result(W * H, {1, 1, 1});
	for(int y = 1; y < H - 1; ++y)
		for(int x = 1; x < W - 1; ++x)
		{
			const int k = y * W + x;
			const float z = view.depth[k][0];
			if(!z)
				continue;
			auto & rgb = result[(H - 1 - y) * W + x];
			// Retain the original painted highlights. Never blur across a silhouette.
			float n = 0;
			rgb = {};
			for(int offset : {-W - 1, -W, -W + 1, -1, 0, 1, W - 1, W, W + 1})
			{
				const int j = k + offset;
				if(view.depth[j][1] != view.depth[k][1] || std::abs(view.depth[j][0] - z) > .025f * z)
					continue;
				const float direct = 1 + sun * view.frame.sun[3] * .27f * (mask[j][0] - .86f);
				for(int c = 0; c < 3; ++c)
					rgb[c] += direct + bounce * (.23f * (gi[j][3] - 1) + .22f * gi[j][c]) + water * .30f * mirror[j][3] * (mirror[j][c] - .35f);
				n += 1;
			}
			for(auto & v : rgb)
				v = std::clamp(v / n, .65f, 1.15f);
		}
	return result;
}
}

TownLightMap lightTown(int type, const std::vector<TownSurface> & layers, int quality, float sun, float bounce, float water)
{
	if(!quality || type < 0 || type >= 12 || layers.empty())
		return {};
	@autoreleasepool
	{
		if(@available(macOS 11.0, *))
		{
			auto device = MTLCreateSystemDefaultDevice();
			if(device.supportsRaytracing && device.hasUnifiedMemory)
			{
				View view(type, layers, quality);
				if(!view.triangles.empty())
					return render(device, view, sun, bounce, water);
			}
		}
	}
	return {};
}
}
