/*
 * TownField.cpp
 *
 * Depth decoding adapted from flamacore's hd2d-win/src/town.cpp and scene.h.
 * Copyright (c) 2026 flamacore. Licensed under the MIT License; see the
 * accompanying hd2d/flamacore/LICENSE for the full license text.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */
#include "TownField.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <limits>
#include <span>
#include <zlib.h>

namespace hd2d
{
namespace
{
	constexpr int TOWN_W = 800;
	constexpr int TOWN_H = 374;
	constexpr int SHAPE_FOCAL_LENGTH = 858;
	constexpr int FAR_ROW = -200;
	constexpr std::size_t PIXEL_COUNT = static_cast<std::size_t>(TOWN_W) * TOWN_H;
	constexpr std::size_t HEADER_SIZE = 10;
	constexpr std::size_t LAMP_RECORD_SIZE = 8;
	constexpr std::size_t TOWN_COUNT = 12;
	constexpr std::size_t DEPTH_AND_MASK_SIZE = HEADER_SIZE + PIXEL_COUNT * 6;
	constexpr std::size_t MAX_DECOMPRESSED_SIZE = DEPTH_AND_MASK_SIZE + (16u << 20);
	constexpr std::size_t MAX_FILE_SIZE = 64u << 20;
	constexpr std::size_t MAX_SURFACE_PIXELS = 4u << 20;

	struct Own
	{
		int type;
		int id;
		float depth;
		int soft;
	};

	constexpr Own OWN[] = {
		{0, 36, 9.f, 2}, {0, 43, 9.f, 2}, {1, 36, 2.6f, 0}, {1, 43, 2.6f, 0},
		{3, 26, 2.2f, 2}, {3, 21, 6.f, 2}, {4, 17, 0.f, 1}, {5, 21, 0.f, 2},
		{8, 26, 9.f, 2}, {8, 36, 0.f, 1}, {8, 43, 0.f, 1}, {9, 26, 12.f, 2},
		{10, 31, 0.f, 1}, {10, 38, 0.f, 1}, {10, 6, 0.f, 1}, {10, 20, 0.f, 1},
		{11, 26, 9.f, 2}, {11, 33, 0.f, 1}, {11, 40, 0.f, 1}, {11, 16, 0.f, 1},
	};

	std::uint16_t readU16(const std::uint8_t * p)
	{
		return static_cast<std::uint16_t>(p[0]) | static_cast<std::uint16_t>(p[1] << 8);
	}

	std::uint32_t readU32(const std::uint8_t * p)
	{
		return static_cast<std::uint32_t>(p[0]) |
			(static_cast<std::uint32_t>(p[1]) << 8) |
			(static_cast<std::uint32_t>(p[2]) << 16) |
			(static_cast<std::uint32_t>(p[3]) << 24);
	}

	std::int16_t readI16(const std::uint8_t * p)
	{
		const std::uint16_t value = readU16(p);
		return value < 0x8000u ? static_cast<std::int16_t>(value) : static_cast<std::int16_t>(static_cast<int>(value) - 0x10000);
	}

	float decodeDepth(std::uint16_t value)
	{
		return std::exp2((value / 65535.f - .05f) / .9f * 5.f);
	}

	std::uint16_t encodeDepth(float depth)
	{
		const float value = std::clamp(std::log2(depth) / 5.f * .9f + .05f, 0.f, 1.f);
		return static_cast<std::uint16_t>(value * 65535.f);
	}

	float groundAt(float y)
	{
		return (TOWN_H - FAR_ROW) / (std::max(y, -100.f) - FAR_ROW);
	}

	bool lies(int type, int id, std::int64_t x, std::int64_t y)
	{
		return type == 0 && y >= 181 && (id == 6 || id == 20 || ((id == 8 || id == 9) && (x < 575 || y >= 205)));
	}

	bool decompress(std::span<const std::uint8_t> compressed, std::vector<std::uint8_t> & output)
	{
		if (compressed.empty() || compressed.size() > std::numeric_limits<uInt>::max())
			return false;

		z_stream stream{};
		stream.next_in = const_cast<Bytef *>(reinterpret_cast<const Bytef *>(compressed.data()));
		stream.avail_in = static_cast<uInt>(compressed.size());
		if (inflateInit(&stream) != Z_OK)
			return false;

		std::array<std::uint8_t, 32768> block{};
		bool valid = false;
		for (;;)
		{
			stream.next_out = block.data();
			stream.avail_out = static_cast<uInt>(block.size());
			const uInt inputBefore = stream.avail_in;
			const int result = inflate(&stream, Z_NO_FLUSH);
			const std::size_t produced = block.size() - stream.avail_out;
			if (produced > MAX_DECOMPRESSED_SIZE - output.size())
				break;
			output.insert(output.end(), block.data(), block.data() + produced);
			if (result == Z_STREAM_END)
			{
				valid = stream.avail_in == 0;
				break;
			}
			if (result != Z_OK || (produced == 0 && stream.avail_in == inputBefore))
				break;
		}
		inflateEnd(&stream);
		return valid;
	}

	bool validDimensions(int w, int h)
	{
		return w > 0 && h > 0 && static_cast<std::size_t>(w) <= MAX_SURFACE_PIXELS / static_cast<std::size_t>(h);
	}

} // namespace

float TownSurface::at(float X, float Y) const
{
	if (w <= 0 || h <= 0 || depth.size() != static_cast<std::size_t>(w) * static_cast<std::size_t>(h) || !std::isfinite(X) || !std::isfinite(Y))
		return 0.f;
	const float localX = std::clamp(X - x, 0.f, static_cast<float>(w - 1));
	const float localY = std::clamp(Y - y, 0.f, static_cast<float>(h - 1));
	const int px = static_cast<int>(localX);
	const int py = static_cast<int>(localY);
	return depth[static_cast<std::size_t>(py) * w + px];
}

bool TownField::load(const std::filesystem::path & path, int type)
{
	ground = {};
	type_ = -1;
	loaded_ = false;
	lamps_.clear();
	accumulatedDepth_.clear();

	if (type < 0 || static_cast<std::size_t>(type) >= TOWN_COUNT)
		return false;

	std::error_code error;
	const std::uintmax_t fileSize = std::filesystem::file_size(path, error);
	if (error || fileSize < TOWN_COUNT * sizeof(std::uint32_t) + sizeof(std::uint32_t) || fileSize > MAX_FILE_SIZE || fileSize > std::numeric_limits<std::size_t>::max() || fileSize > static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max()))
		return false;

	std::vector<std::uint8_t> file(static_cast<std::size_t>(fileSize));
	std::ifstream input(path, std::ios::binary);
	if (!input || !input.read(reinterpret_cast<char *>(file.data()), static_cast<std::streamsize>(file.size())))
		return false;

	std::array<std::uint32_t, TOWN_COUNT + 1> offsets{};
	for (std::size_t i = 0; i < offsets.size(); ++i)
		offsets[i] = readU32(file.data() + i * sizeof(std::uint32_t));
	for (std::size_t i = 0; i < TOWN_COUNT; ++i)
		if (offsets[i] < offsets.size() * sizeof(std::uint32_t) || offsets[i] > offsets[i + 1] || offsets[i + 1] > file.size())
			return false;

	const std::size_t begin = offsets[static_cast<std::size_t>(type)];
	const std::size_t end = offsets[static_cast<std::size_t>(type) + 1];
	std::vector<std::uint8_t> decoded;
	if (!decompress(std::span<const std::uint8_t>(file.data() + begin, end - begin), decoded) || decoded.size() < DEPTH_AND_MASK_SIZE || (decoded.size() - DEPTH_AND_MASK_SIZE) % LAMP_RECORD_SIZE != 0)
		return false;

	const std::uint8_t * lo = decoded.data() + HEADER_SIZE;
	const std::uint8_t * hi = lo + PIXEL_COUNT;
	const std::uint8_t * sky = hi + PIXEL_COUNT;
	const std::uint8_t * water = sky + PIXEL_COUNT;
	std::vector<std::uint16_t> cumulative(PIXEL_COUNT);

	ground.x = 0;
	ground.y = 0;
	ground.w = TOWN_W;
	ground.h = TOWN_H;
	ground.soft = 0;
	ground.depth.resize(PIXEL_COUNT);
	ground.alpha.assign(PIXEL_COUNT, 255);
	ground.sky.assign(sky, sky + PIXEL_COUNT);
	ground.water.assign(water, water + PIXEL_COUNT);
	ground.lamp.assign(PIXEL_COUNT, 0);
	for (int y = 0; y < TOWN_H; ++y)
		for (int x = 0; x < TOWN_W; ++x)
		{
			const std::size_t index = static_cast<std::size_t>(y) * TOWN_W + x;
			const std::uint16_t delta = static_cast<std::uint16_t>(lo[index] | static_cast<std::uint16_t>(hi[index] << 8));
			cumulative[index] = static_cast<std::uint16_t>(delta + (y ? cumulative[index - TOWN_W] : 0));
			ground.depth[index] = decodeDepth(cumulative[index]);
		}

	const std::size_t lampCount = (decoded.size() - DEPTH_AND_MASK_SIZE) / LAMP_RECORD_SIZE;
	lamps_.reserve(lampCount);
	const std::uint8_t * record = decoded.data() + DEPTH_AND_MASK_SIZE;
	for (std::size_t i = 0; i < lampCount; ++i, record += LAMP_RECORD_SIZE)
		lamps_.push_back({record[0], record[1], record[2], record[3], readI16(record + 4), readI16(record + 6)});

	lightUp(255, TOWN_W, TOWN_H, ground.lamp);
	accumulatedDepth_ = ground.depth;
	type_ = type;
	loaded_ = true;
	return true;
}

void TownField::lightUp(int id, int w, int h, std::vector<std::uint8_t> & lamp) const
{
	if (!validDimensions(w, h) || lamp.size() != static_cast<std::size_t>(w) * h)
		return;
	for (const LampRecord & light : lamps_)
	{
		const int lx = light.x;
		const int ly = light.y;
		if (light.id != id || lx < 0 || ly < 0 || static_cast<std::int64_t>(lx) + light.len > w || ly >= h)
			continue;
		const std::size_t start = static_cast<std::size_t>(ly) * w + lx;
		std::fill_n(lamp.begin() + static_cast<std::ptrdiff_t>(start), light.len, static_cast<std::uint8_t>(128 + light.who / 2));
	}
}

TownSurface TownField::place(int id, int x, int y, int w, int h, const std::vector<std::uint8_t> & alpha)
{
	TownSurface surface;
	if (!loaded_ || !validDimensions(w, h) || alpha.size() != static_cast<std::size_t>(w) * h || accumulatedDepth_.size() != PIXEL_COUNT)
		return surface;

	const std::size_t count = static_cast<std::size_t>(w) * h;
	const auto own = std::find_if(std::begin(OWN), std::end(OWN), [this, id](const Own & item) { return item.type == type_ && item.id == id; });
	const float fixed = own == std::end(OWN) ? 0.f : own->depth;
	surface.x = x;
	surface.y = y;
	surface.w = w;
	surface.h = h;
	surface.soft = own == std::end(OWN) ? 0 : own->soft;
	surface.alpha = alpha;
	surface.depth.resize(count);
	surface.lamp.assign(count, 0);
	surface.thickness = std::clamp(std::min(w, h) * .55f, 8.f, 90.f);
	lightUp(id, w, h, surface.lamp);

	const auto solid = [&alpha, w, h](int px, int py)
	{
		return px >= 0 && py >= 0 && px < w && py < h && alpha[static_cast<std::size_t>(py) * w + px] > 170;
	};
	std::vector<float> foot(static_cast<std::size_t>(w), -1e6f);
	std::vector<float> z(static_cast<std::size_t>(w));
	std::vector<float> smoothedZ(static_cast<std::size_t>(w));
	for (int px = 0; px < w; ++px)
		for (int py = h - 1; py >= 0; --py)
			if (solid(px, py) && !lies(type_, id, static_cast<std::int64_t>(x) + px, static_cast<std::int64_t>(y) + py))
			{
				foot[px] = static_cast<float>(py) + 1.f;
				break;
			}
	for (int px = 1; px < w; ++px)
		foot[px] = std::max(foot[px], foot[px - 1] - .5f);
	for (int px = w - 2; px >= 0; --px)
		foot[px] = std::max(foot[px], foot[px + 1] - .5f);

	for (int px = 0; px < w; ++px)
	{
		const int townX = static_cast<int>(std::clamp<std::int64_t>(static_cast<std::int64_t>(x) + px, 0, TOWN_W - 1));
		const std::int64_t townY = static_cast<std::int64_t>(y) + static_cast<int>(foot[px]) + 1;
		if (fixed > 0.f)
			z[px] = fixed;
		else if (townY >= TOWN_H - 1)
			z[px] = groundAt(static_cast<float>(std::min<std::int64_t>(townY, TOWN_H + 4)));
		else
		{
			const int sampleY = static_cast<int>(std::clamp<std::int64_t>(townY, 0, TOWN_H - 1));
			z[px] = accumulatedDepth_[static_cast<std::size_t>(sampleY) * TOWN_W + townX];
		}
	}

	std::vector<int> piece(static_cast<std::size_t>(w), -1);
	int pieceCount = 0;
	for (int px = 0; px < w; ++px)
	{
		bool any = false;
		for (int py = 0; py < h && !any; ++py)
			any = solid(px, py) && !lies(type_, id, static_cast<std::int64_t>(x) + px, static_cast<std::int64_t>(y) + py);
		if (any)
			piece[px] = px && piece[px - 1] >= 0 ? piece[px - 1] : pieceCount++;
	}
	if (pieceCount && fixed <= 0.f)
	{
		for (int px = 1; px < w; ++px)
			if (piece[px] < 0)
			{
				piece[px] = piece[px - 1];
				z[px] = z[px - 1];
			}
			else if (piece[px] == piece[px - 1])
				z[px] = std::min(z[px], z[px - 1] * (1.f + 1.f / SHAPE_FOCAL_LENGTH));
		for (int px = w - 2; px >= 0; --px)
			if (piece[px] < 0)
			{
				piece[px] = piece[px + 1];
				z[px] = z[px + 1];
			}
			else if (piece[px] == piece[px + 1])
				z[px] = std::min(z[px], z[px + 1] * (1.f + 1.f / SHAPE_FOCAL_LENGTH));
	}
	for (int px = 0; px < w; ++px)
	{
		float sum = 0.f;
		int samples = 0;
		for (int offset = -7; offset <= 7; ++offset)
			if (px + offset >= 0 && px + offset < w && piece[px + offset] == piece[px])
			{
				sum += z[px + offset];
				++samples;
			}
		smoothedZ[px] = samples ? sum / samples : z[px];
	}

	std::vector<float> inside(count);
	for (int py = 0; py < h; ++py)
		for (int px = 0; px < w; ++px)
		{
			float & distance = inside[static_cast<std::size_t>(py) * w + px];
			if (!solid(px, py))
			{
				distance = 0.f;
				continue;
			}
			const bool side = static_cast<std::int64_t>(x) + px <= 1 || static_cast<std::int64_t>(x) + px >= TOWN_W - 2;
			distance = side ? 1e3f : 1.f;
			if (px)
				distance = std::min(side ? 1e3f : 1e6f, inside[static_cast<std::size_t>(py) * w + px - 1] + 1.f);
			else if (!side)
				distance = 1.f;
			if (py)
				distance = std::min(distance, inside[static_cast<std::size_t>(py - 1) * w + px] + 1.f);
		}
	for (int py = h - 1; py >= 0; --py)
		for (int px = w - 1; px >= 0; --px)
		{
			float & distance = inside[static_cast<std::size_t>(py) * w + px];
			if (px + 1 < w)
				distance = std::min(distance, inside[static_cast<std::size_t>(py) * w + px + 1] + 1.f);
			else if (static_cast<std::int64_t>(x) + px < TOWN_W - 2)
				distance = std::min(distance, 1.f);
			if (py + 1 < h)
				distance = std::min(distance, inside[static_cast<std::size_t>(py + 1) * w + px] + 1.f);
		}

	const float radius = std::clamp(std::min(w, h) * .3f, 5.f, 34.f);
	for (int py = 0; py < h; ++py)
		for (int px = 0; px < w; ++px)
		{
			const std::size_t index = static_cast<std::size_t>(py) * w + px;
			const float up = std::max(foot[px] - py, 0.f);
			const float edge = std::clamp(inside[index] / radius, 0.f, 1.f);
			const float round = 1.f - std::sqrt(1.f - (1.f - edge) * (1.f - edge));
			const std::int64_t townX = static_cast<std::int64_t>(x) + px;
			const std::int64_t townY = static_cast<std::int64_t>(y) + py;
			const bool flat = lies(type_, id, townX, townY);
			float depth = 0.f;
			if (flat && townY >= 0 && townY < TOWN_H)
				depth = ground.at(520.f, static_cast<float>(townY));
			else if (flat)
				depth = groundAt(static_cast<float>(std::min<std::int64_t>(townY, TOWN_H + 4)));
			else
				depth = smoothedZ[px] * (1.f + .10f * up / SHAPE_FOCAL_LENGTH + (fixed > 0.f ? 0.f : round * std::min(up / radius, 1.f) * radius * .8f / SHAPE_FOCAL_LENGTH));
			if (!(depth > 0.f) || !std::isfinite(depth))
				depth = groundAt(static_cast<float>(std::clamp<std::int64_t>(townY, -100, TOWN_H + 4)));
			surface.depth[index] = decodeDepth(encodeDepth(depth));
			if (surface.soft != 2 && alpha[index] > 127 && townX >= 0 && townY >= 0 && townX < TOWN_W && townY < TOWN_H)
				accumulatedDepth_[static_cast<std::size_t>(townY) * TOWN_W + static_cast<std::size_t>(townX)] = depth;
		}
	return surface;
}

} // namespace hd2d
