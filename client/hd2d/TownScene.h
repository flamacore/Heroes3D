/*
 * TownScene.h, part of VCMI engine
 * License: GNU General Public License v2.0 or later
 */
#pragma once

#include "TownCamera.h"
#include "render/Canvas.h"
#include "../../hd2d/TownField.h"
#include "../../hd2d/config.h"
#include "../../hd2d/apple/TownLighting.h"
#include <mach-o/dyld.h>

namespace hd2d
{
// Cache geometry independently of animation frames. A single atlas keeps the
// original paint order without changing SDL render targets for every building.
class TownScene
{
	struct Sample
	{
		float x, y, depth;
		size_t owner;
	};
	int type = -1;
	TownField field;
	std::vector<TownSurface> layers;
	std::vector<Point> origins;
	std::vector<Sample> samples;
	std::vector<Canvas::MeshPoint> vertices;
	std::vector<int> indices;
	std::array<float, 4> settingsUsed{-1, 0, 0, 0};
	float lastX = 99, lastY = 99;
	size_t area = 0;

	void mesh(size_t index)
	{
		const auto & layer = layers[index];
		const auto & offset = origins[index];
		// Mirror the landscape beyond its painted boundary for oblique views.
		const int padX = index ? 0 : 64;
		const int padY = index ? 0 : 32;
		const int step = index ? 3 : 2;
		const int nx = (layer.w + 2 * padX + step - 1) / step;
		const int ny = (layer.h + 2 * padY + step - 1) / step;
		for(int j = 0; j <= ny; ++j)
			for(int i = 0; i <= nx; ++i)
			{
				const float x = float(i * (layer.w + 2 * padX)) / nx - padX;
				const float y = float(j * (layer.h + 2 * padY)) / ny - padY;
				const float u = std::min(std::abs(x), 2 * layer.w - x);
				const float v = std::min(std::abs(y), 2 * layer.h - y);
				const float d = layer.at(layer.x + u, layer.y + v);
				const int k = static_cast<int>(vertices.size());
				samples.push_back({layer.x + x, layer.y + y, d, index});
				vertices.push_back({0, 0, (offset.x + u) / size.x, (offset.y + v) / size.y, {1, 1, 1}});
				if(i && j)
					indices.insert(indices.end(), {k - nx - 2, k - nx - 1, k, k - nx - 2, k, k - 1});
			}
	}

	// The soft parts of some DEF files include a rectangle of painted sky.
	// Use the painter's colour difference to recover its coverage (town.cpp).
	float skyCoverage(const TownSurface & l, int x, int y) const
	{
		if(l.colors.empty() || !l.soft)
			return 1;
		const int u = std::clamp(x - l.x, 0, l.w - 1);
		const int v = std::clamp(y - l.y, 0, l.h - 1);
		const uint32_t front = l.colors[v * l.w + u];
		if((front >> 24) < 150)
			return 1;
		const uint32_t back = layers[0].colors[y * 800 + x];
		int difference = 0;
		for(int shift : {0, 8, 16})
			difference = std::max(difference, std::abs(int((front >> shift) & 255) - int((back >> shift) & 255)));
		return std::clamp((difference - 4) * 7.f / 255, 0.f, 1.f);
	}

	void illuminate(const Canvas & atlas)
	{
		const auto & cfg = hd::cfg;
		const std::array<float, 4> options{float(cfg.ray_quality), cfg.ray_sun, cfg.ray_bounce, cfg.ray_water};
		if(settingsUsed == options)
			return;
		settingsUsed = options;
		if(layers[0].colors.empty())
		{
			const auto colors = atlas.readLogicalRGBA();
			if(colors.size() == size_t(size.x * size.y))
				for(size_t i = 0; i < layers.size(); ++i)
				{
					auto & layer = layers[i];
					layer.colors.resize(layer.w * layer.h);
					for(int y = 0; y < layer.h; ++y)
					{
						const int src = (origins[i].y + y) * size.x + origins[i].x;
						std::copy_n(colors.data() + src, layer.w, layer.colors.data() + y * layer.w);
					}
				}
		}
		const auto light = lightTown(type, layers, cfg.ray_quality, cfg.ray_sun, cfg.ray_bounce, cfg.ray_water);
		// A light sample belongs only to its visible surface. Otherwise a moving
		// chimney leaves a second, stationary silhouette in the sky behind it.
		std::vector<size_t> owner(800 * 374);
		for(size_t i = 1; i < layers.size(); ++i)
		{
			const auto & l = layers[i];
			if(l.soft == 2)
				continue;
			for(int y = std::max(0, l.y); y < std::min(374, l.y + l.h); ++y)
				for(int x = std::max(0, l.x); x < std::min(800, l.x + l.w); ++x)
					if(l.alpha[(y - l.y) * l.w + x - l.x] > 127)
						owner[y * 800 + x] = i;
		}
		for(size_t i = 0; i < vertices.size(); ++i)
		{
			const int x = std::clamp(int(samples[i].x), 0, 799);
			const int y = std::clamp(int(samples[i].y), 0, 373);
			const int k = y * 800 + x;
			// Animated smoke includes some of the original sky. Applying a
			// building shadow here would expose the rectangular matte.
			const bool sky = layers[0].sky[k] > 127;
			vertices[i].opacity = sky ? skyCoverage(layers[samples[i].owner], x, y) : 1.f;
			vertices[i].light = !sky && light.size() == 800 * 374 && samples[i].owner == owner[k] ? light[k] : std::array<float, 3>{1, 1, 1};
		}
	}

public:
	Point size{1024, 0};

	bool begin(const std::string & key)
	{
		static const std::array<std::string, 12> names{"castle", "rampart", "tower", "inferno", "necropolis", "dungeon", "stronghold", "fortress", "conflux", "cove", "factory", "bulwark"};
		const auto town = key.substr(key.rfind(':') + 1);
		const auto found = std::find(names.begin(), names.end(), town);
		if(found == names.end())
			return false;
		type = int(found - names.begin());
		uint32_t len = 0;
		_NSGetExecutablePath(nullptr, &len);
		std::vector<char> exe(len);
		if(!len || _NSGetExecutablePath(exe.data(), &len))
			return false;
		auto path = std::filesystem::path(exe.data()).parent_path().parent_path() / "Resources" / "Heroes3D" / "towns.bin";
		if(!field.load(path, type))
		{
			logGlobal->warn("Heroes3D: unavailable depth for %s", key);
			return false;
		}
		layers.emplace_back();
		return true;
	}

	bool accepts(int w, int h) const
	{
		return w > 0 && h > 0 && w <= 800 && h <= 374 && area + w * h <= 3000000;
	}

	size_t add(int id, Point position, Point dimensions, const std::vector<uint8_t> & mask)
	{
		area += dimensions.x * dimensions.y;
		layers.push_back(field.place(id, position.x, position.y, dimensions.x, dimensions.y, mask));
		return layers.size() - 1;
	}

	void finish()
	{
		layers[0] = std::move(field.ground);
		field = {};
		int x = 2, y = 2;
		for(const auto & layer : layers)
		{
			if(layer.depth.size() != size_t(layer.w * layer.h) || layer.depth.empty())
				return;
			if(x + layer.w + 2 > size.x)
			{
				x = 2;
				y = size.y + 2;
			}
			origins.emplace_back(x, y);
			x += layer.w + 4;
			size.y = std::max(size.y, y + layer.h + 2);
		}
		if(size.y > 4096)
			return;
		for(size_t i = 0; i < layers.size(); ++i)
			mesh(i);
		logGlobal->info("Heroes3D town %d: %d structures, %d vertices, atlas %d x %d", type, layers.size() - 1, samples.size(), size.x, size.y);
	}

	Point origin(size_t index) const { return origins.at(index); }
	bool ready() const { return !vertices.empty(); }

	bool draw(Canvas & to, const Canvas & atlas, const Point & at, float yaw, float pitch)
	{
		illuminate(atlas);
		if(lastX != yaw || lastY != pitch)
		{
			const TownCamera camera(800, 374, yaw, pitch);
			for(size_t i = 0; i < samples.size(); ++i)
			{
				const auto & p = samples[i];
				const auto xy = camera.project(p.x, p.y, p.depth);
				vertices[i].x = xy[0];
				vertices[i].y = xy[1];
			}
			lastX = yaw;
			lastY = pitch;
		}
		return to.drawProjected(atlas, at, vertices, indices);
	}

	Point transform(const Point & p, size_t index, bool inverse, float yaw, float pitch) const
	{
		const auto & layer = layers.at(index);
		const TownCamera camera(800, 374, yaw, pitch);
		const auto xy = inverse ? camera.pick(p.x, p.y, layer) : camera.project(p.x, p.y, layer.at(p.x, p.y));
		return Point(int(std::lround(xy[0])), int(std::lround(xy[1])));
	}
};
}
