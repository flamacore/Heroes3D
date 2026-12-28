/*
 * TownField.h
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
#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace hd2d
{

struct TownSurface
{
	int x = 0;
	int y = 0;
	int w = 0;
	int h = 0;
	int soft = 0;
	std::vector<float> depth;
	std::vector<uint32_t> colors;
	std::vector<std::uint8_t> alpha;
	std::vector<std::uint8_t> sky;
	std::vector<std::uint8_t> water;
	std::vector<std::uint8_t> lamp;
	float thickness = 0;

	float at(float X, float Y) const;
};

class TownField
{
public:
	TownSurface ground;

	bool load(const std::filesystem::path & path, int type);
	TownSurface place(int id, int x, int y, int w, int h, const std::vector<std::uint8_t> & alpha);

private:
	struct LampRecord
	{
		std::uint8_t id = 0;
		std::uint8_t len = 0;
		std::uint8_t who = 0;
		std::uint8_t n = 0;
		std::int16_t x = 0;
		std::int16_t y = 0;
	};

	int type_ = -1;
	bool loaded_ = false;
	std::vector<LampRecord> lamps_;
	std::vector<float> accumulatedDepth_;

	void lightUp(int id, int w, int h, std::vector<std::uint8_t> & lamp) const;
};

} // namespace hd2d
