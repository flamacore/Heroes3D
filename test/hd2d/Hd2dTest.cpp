/*
 * Hd2dTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"

#include "../../client/hd2d/TownCamera.h"
#include "../../hd2d/config.h"
#include "../../hd2d/TownField.h"
#include "../../hd2d/passes.h"
#include "../../hd2d/apple/MetalShader.h"
#include "../../hd2d/poses.h"
#include "../../hd2d/scene.h"

using namespace hd;

TEST(Hd2dTest, LandOfPond)
{
	// 4 x 4 tiles of water in the middle of 12 x 12 tiles of grass
	MapData map;
	map.w = map.h = 12;
	map.n = 2;
	map.px.resize(2 * 32 * 32, 0xff207020);
	std::fill(map.px.begin() + 32 * 32, map.px.end(), static_cast<uint32_t>(LIQ_WATER) << 24 | 0x803010u);
	map.cell.resize(12 * 12 * 4);
	for(int i = 0; i < 12 * 12; i++)
	{
		const bool water = i % 12 >= 4 && i % 12 < 8 && i / 12 >= 4 && i / 12 < 8;
		map.cell[i * 4] = water ? 2 : 1;
		map.cell[i * 4 + 3] = water ? T_WATER : T_GRASS;
	}
	make_land(map, 0);

	const Land & land = map.land[0];
	const auto shore = [&land](int x, int y)
	{
		return land.shore[(y / 4) * land.sw + x / 4];
	};
	EXPECT_NEAR(shore(192, 192), 64, 5);
	EXPECT_NEAR(shore(128, 192), 0, 5);
	EXPECT_NEAR(shore(32, 192), -96, 6);
	EXPECT_LT(land_height(land, 192, 192), -20);
	EXPECT_GT(land_height(land, 30, 30), -12);
}

TEST(Hd2dTest, CameraPicksProjectedPoint)
{
	Land flat;
	flat.w = flat.h = 200;
	flat.z.resize(200 * 200, 0);
	const Camera camera = camera_for(800, 800, 0, 1600, 900);
	for(float x : {600.f, 800.f, 1000.f})
		for(float y : {700.f, 800.f, 900.f})
		{
			float u;
			float v;
			float depth;
			float px;
			float py;
			ASSERT_TRUE(camera_project(camera, x, y, 0, u, v, depth));
			ASSERT_TRUE(camera_pick(camera, flat, u, v, px, py));
			EXPECT_NEAR(px, x, 1);
			EXPECT_NEAR(py, y, 1);
		}
}

TEST(Hd2dTest, CameraStaysOnMap)
{
	float last = 0;
	for(int x = -500; x <= 72 * 32 + 500; x += 10)
	{
		Camera camera = camera_for(x, 1000, 0, 1600, 900);
		camera_edges(camera, 72, 72);
		EXPECT_GT(camera.tx, 0);
		EXPECT_LT(camera.tx, 72 * 32);
		if(x > -500)
		{
			EXPECT_GE(camera.tx, last - .1f);
			EXPECT_LE(camera.tx, last + 10.1f);
		}
		last = camera.tx;
	}
}

TEST(Hd2dTest, CameraTurnsWithoutJumps)
{
	for(int width : {36, 252})
		for(int height : {36, 252})
			for(float position : {0.f, .05f, .5f, 1.f})
			{
				const float x = width * 32 * position;
				const float y = height * 32 * position;
				Camera last;
				for(int i = 0; i <= 470; i++)
				{
					Camera camera = camera_for(x, y, 0, 1600, 900);
					camera.pitch = (28 + i * .1f) / 57.29578f;
					camera_edges(camera, width, height);
					if(i > 0)
					{
						ASSERT_NEAR(camera.tx, last.tx, 32);
						ASSERT_NEAR(camera.ty, last.ty, 32);
					}
					last = camera;

					// The centre of the original view stays visible
					float u;
					float v;
					float depth;
					ASSERT_TRUE(camera_project(camera, x, y, 0, u, v, depth));
					ASSERT_NEAR(u, .5f, .501f);
					ASSERT_NEAR(v, .5f, .501f);
				}
			}
}

TEST(Hd2dTest, SettingsAreClamped)
{
	const Config before = cfg;
	EXPECT_TRUE(config_set("bloom", 1000));
	EXPECT_LE(cfg.bloom, 10);
	EXPECT_FALSE(config_set("unknown", 1));
	EXPECT_FALSE(config_set("bloom", NAN));
	cfg = before;
}

TEST(Hd2dTest, PosesBetweenImages)
{
	Spr creature = {};
	creature.anim = 1;
	creature.frames = 6;
	const auto image = [&creature](int number)
	{
		creature.frame = number;
		creature.u = number * 100;
		return creature;
	};
	PoseTrack track;
	EXPECT_EQ(track.advance(image(0), 2, 10, .016), 1); // Nothing to blend with yet
	EXPECT_EQ(track.advance(image(1), 2, 10.1, .016), 1);
	EXPECT_EQ(track.steps, 4);
	EXPECT_EQ(track.advance(image(1), 2, 10.13, .016), 2);
	EXPECT_EQ(track.advance(image(1), 2, 10.3, .016), 4); // The image itself
	EXPECT_EQ(track.advance(image(4), 2, 10.4, .016), 1); // Skipped images are not blended
	EXPECT_EQ(track.steps, 1);
}

TEST(Hd2dTest, MetalShaders)
{
	MetalLayout layout;
	const std::string vertex = metal_shader(
		"#version 320 es\nlayout(location = 2) in vec4 a_c; // comment\nuniform vec4 u_a, u_b[3];\nuniform float u_time;\nflat out int v_kind;\n"
		"void main() { v_kind = int(a_c.x); gl_Position = u_a; }\n",
		true,
		layout
	);
	const std::string fragment = metal_shader(
		"#define NIGHT\nflat in int v_kind;\nuniform float u_time;\nuniform sampler2D u_from[2], u_fog;\nlayout(location = 0) out vec4 o_f[2];\n"
		"#ifdef NIGHT\nuniform vec3 u_moon;\n#else\nuniform vec3 u_sun;\n#endif\n"
		"const vec2 P[2] = vec2[](vec2(0, 1),\n\tvec2(1, 0));\nvoid get(out vec4 c) { c = vec4(P[0], 0, 1); }\nvoid main() { get(o_f[0]); }\n",
		false,
		layout
	);
	const auto has = [](const std::string & text, const std::string & part)
	{
		return text.find(part) != std::string::npos;
	};
	// Both stages use the same places: u_a, three times u_b, u_time, u_moon
	EXPECT_EQ(layout.slots, 6);
	EXPECT_EQ(layout.textures, 3);
	EXPECT_EQ(layout.attributes, 1u << 2);
	EXPECT_TRUE(has(vertex, "float u_time = uniforms[4].x;"));
	EXPECT_TRUE(has(fragment, "float u_time = uniforms[4].x;"));
	EXPECT_TRUE(has(vertex, "int v_kind [[user(v_kind)]] [[flat]];"));
	EXPECT_TRUE(has(fragment, "constant vec2 P[2] = {vec2(0, 1),\n\tvec2(1, 0)};"));
	EXPECT_TRUE(has(fragment, "void get(thread vec4 & c)"));
	EXPECT_TRUE(has(fragment, "o.c1 = s.o_f[1];"));
	EXPECT_TRUE(has(fragment, "sampler2DBorder u_fog"));
	EXPECT_FALSE(has(fragment, "u_sun"));
}

TEST(Hd2dTest, TownPicksProjectedBuilding)
{
	for(float turn = -2.f; turn <= 2.f; turn += .25f)
		for(float tilt = -2.f; tilt <= 2.f; tilt += .25f)
		{
			const hd2d::TownCamera camera(800, 374, turn, tilt);
			for(float depth : {.83f, 1.f, 1.3f, 2.1f, 6.f, 12.f, 32.f})
				for(float x : {0.f, 167.f, 400.f, 799.f})
					for(float y : {0.f, 80.f, 187.f, 373.f})
					{
						const auto screen = camera.project(x, y, depth);
						const auto local = camera.unproject(screen[0], screen[1], depth);
						EXPECT_NEAR(x, local[0], .001f);
						EXPECT_NEAR(y, local[1], .001f);
						if(!turn && !tilt)
						{
							EXPECT_NEAR(x, screen[0], .001f);
							EXPECT_NEAR(y, screen[1], .001f);
						}
					}
			if(std::abs(turn) >= 1.f)
				EXPECT_GT(std::abs(camera.project(400, 187, 1)[0] - camera.project(400, 187, 9)[0]), 10.f);
		}
}

TEST(Hd2dTest, TownDepthFields)
{
	// Independently decoded reference pixels from the twelve source maps.
	const float expected[] = {1.196720f, 1.270937f, 6.871162f, 6.569520f, 1.282791f, 2.360992f,
		1.636081f, 1.137013f, 4.281057f, 1.122211f, 1.830723f, 1.717548f};
	const auto file = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "hd2d/flamacore/towns.bin";
	hd2d::TownField scene;
	EXPECT_FALSE(scene.load(file, -1));
	EXPECT_FALSE(scene.load(file, 12));
	EXPECT_FALSE(scene.load(file.parent_path() / "LICENSE", 0));
	for(int type = 0; type < 12; ++type)
	{
		SCOPED_TRACE(type);
		ASSERT_TRUE(scene.load(file, type));
		ASSERT_EQ(scene.ground.depth.size(), 800 * 374);
		EXPECT_NEAR(scene.ground.at(410, 189), expected[type], .00002f);
		for(const auto depth : scene.ground.depth)
			if(!(depth > .8f && depth < 40.f))
				FAIL() << "Invalid depth " << depth;
		const std::vector<uint8_t> mask(61 * 84, 255);
		const auto tower = scene.place(7, 295, 130, 61, 84, mask);
		ASSERT_EQ(tower.depth.size(), mask.size());
		EXPECT_GT(tower.at(325, 135), tower.at(325, 213));
		for(int x = 296; x < 356; x++)
			EXPECT_NEAR(tower.at(x, 213), tower.at(x - 1, 213), .02f);
		for(float turn : {-2.f, -1.f, 0.f, 1.f, 2.f})
		{
			const hd2d::TownCamera camera(800, 374, turn, .5f);
			for(float x : {298.5f, 325.5f, 352.5f})
				for(float y : {132.5f, 165.5f, 210.5f})
				{
					const auto xy = camera.project(x, y, tower.at(x, y));
					const auto hit = camera.pick(xy[0], xy[1], tower);
					EXPECT_NEAR(hit[0], x, .1f);
					EXPECT_NEAR(hit[1], y, .1f);
				}
		}
		if(type == 0)
		{
			const auto floating = scene.place(36, 375, 130, 61, 84, mask);
			EXPECT_EQ(floating.soft, 2);
			EXPECT_NEAR(floating.at(405, 213), 9, .01f);
		}
	}
}

#ifdef VCMI_HD2D_MAC
TEST(Hd2dTest, TownAndRayControlsAreIndependent)
{
	const Config previous = cfg;
	cfg = config_defaults();
	EXPECT_TRUE(config_set("town_depth", 9));
	EXPECT_EQ(cfg.town_depth, 2);
	EXPECT_TRUE(config_set("ray_quality", 0));
	EXPECT_EQ(cfg.town, 1);
	EXPECT_EQ(cfg.ray_quality, 0);
	EXPECT_TRUE(config_set("ray_quality", 16));
	EXPECT_EQ(cfg.ray_quality, 2);
	EXPECT_TRUE(config_set("ray_water", -1));
	EXPECT_EQ(cfg.ray_water, 0);
	EXPECT_TRUE(config_set("town", 0));
	EXPECT_EQ(cfg.ray_quality, 2);
	cfg = previous;
}
#endif

TEST(Hd2dTest, MetalLightPassFitsSamplerBudget)
{
	MetalLayout layout;
	metal_shader(FS_VS, true, layout);
	const auto translated = metal_shader(LIGHT_FS, false, layout);
	EXPECT_NE(translated.find("u_traceMasks"), std::string::npos);
	EXPECT_NE(translated.find("u_traced"), std::string::npos);
	EXPECT_NE(translated.find("u_traceRefl"), std::string::npos);
	EXPECT_LE(layout.textures, 16);
}
