/*
 * RayLighting.h, part of VCMI engine
 * Ray sampling and history adapted from flamacore's helper/rt.hlsl, see ../flamacore/LICENSE-helper.
 * License: GNU General Public License v2.0 or later
 */
#pragma once
namespace hd
{
inline constexpr const char * lightingKernel = R"MSL(
#include <metal_stdlib>
#include <metal_raytracing>
using namespace metal;
using namespace raytracing;

struct TraceFrame
{
	float4 sun;
	float4 eye;
	float4 lights[48];
	float4 sunColor;
	float4 rays;
	float4 up;
	float4 skyHorizon;
	float4 skyZenith;
	float4 trace;
	uint4 controls;
	float4 camera;
	float4 previous;
	float4 eyeDelta;
};

float noise(float2 p)
{
	return fract(52.982 * fract(dot(p, float2(.06711056f, .00583715f))));
}

float3 vertexAt(device const uint4 * vertices, uint index)
{
	uint4 v = vertices[index];
	return float3(as_type<float>(v.x), as_type<float>(v.y), as_type<float>(v.z));
}

float3 triangleNormal(device const uint4 * vertices, uint primitive)
{
	float3 a = vertexAt(vertices, primitive * 3);
	float3 b = vertexAt(vertices, primitive * 3 + 1);
	float3 c = vertexAt(vertices, primitive * 3 + 2);
	float3 n = cross(b - a, c - a);
	return length_squared(n) > 1e-8f ? normalize(n) : float3(0, 0, -1);
}

float3 basisSide(float3 n, float phi)
{
	float3 axis = abs(n.z) < .99f ? float3(0, 0, 1) : float3(0, 1, 0);
	float3 tangent = normalize(cross(n, axis));
	return tangent * cos(phi) + cross(n, tangent) * sin(phi);
}

float3 cosineDirection(float3 n, float seed, uint sample)
{
	float u = fract(seed + float(sample) * .61803399f);
	float v = fract(seed * .75487766f + float(sample) * .56984029f);
	float r = sqrt(u);
	float phi = 6.2831853f * v;
	float3 axis = abs(n.z) < .99f ? float3(0, 0, 1) : float3(0, 1, 0);
	float3 tangent = normalize(cross(n, axis));
	float3 bitangent = cross(n, tangent);
	return normalize(tangent * (r * cos(phi)) + bitangent * (r * sin(phi)) + n * sqrt(max(0.f, 1.f - u)));
}

bool occluded(primitive_acceleration_structure geometry, float3 origin, float3 direction, float distance)
{
	intersector<triangle_data> test;
	test.assume_geometry_type(geometry_type::triangle);
	test.accept_any_intersection(true);
	ray shadow(origin, direction, 1.5f, distance);
	return test.intersect(shadow, geometry).type != intersection_type::none;
}

float3 surfaceColor(device const uint4 * vertices,
					texture2d<float, access::read> depth,
					texture2d<float, access::read> color,
					constant TraceFrame & f,
					float3 point,
					uint primitive)
{
	uint tint = vertices[primitive * 3].w;
	float3 albedo = float3((tint >> 16) & 255, (tint >> 8) & 255, tint & 255) / 255.f;
	if(point.z > 0.f)
	{
		float2 projected = point.xy * f.eye.x / max(point.z, 1.f) + float2(depth.get_width(), depth.get_height()) * .5f;
		if(all(projected >= 0.f) && all(projected < float2(depth.get_width(), depth.get_height())))
		{
			uint2 src = uint2(projected);
			float z = depth.read(src).r;
			if(abs(z - point.z) < max(14.f, point.z * .002f))
				albedo = color.read(src).rgb;
		}
	}
	return albedo;
}

float3 toSun(constant TraceFrame & f, float3 p)
{
	return normalize(f.rays.xyz + f.rays.w * p);
}

float3 sunlit(primitive_acceleration_structure geometry,
			  device const uint4 * vertices,
			  constant TraceFrame & f,
			  float3 p,
			  uint primitive)
{
	float3 n = triangleNormal(vertices, primitive);
	float3 direction = toSun(f, p);
	float ndl = dot(n, f.sun.xyz);
	if(ndl <= 0.f)
	{
		n = -n;
		ndl = dot(n, f.sun.xyz);
	}
	if(ndl <= 0.f || occluded(geometry, p + n * 2.f, direction, 100000.f))
		return float3(0.f);
	return f.sunColor.rgb * f.sun.w * ndl;
}

float3 rotateView(float3 d, float angle)
{
	float c = cos(angle), s = sin(angle);
	return float3(d.x * c + d.y * s, d.y * c - d.x * s, d.z);
}

kernel void illuminate(primitive_acceleration_structure geometry [[buffer(0)]],
                       constant TraceFrame & f [[buffer(1)]],
                       device const uint4 * vertices [[buffer(2)]],
                       texture2d<float, access::read> depth [[texture(0)]],
                       texture2d<float, access::read> normal [[texture(1)]],
                       texture2d<float, access::read> color [[texture(2)]],
                       texture2d<float, access::write> bounceOut [[texture(3)]],
                       texture2d<float, access::write> visibilityOut [[texture(4)]],
                       texture2d<float, access::write> reflectionOut [[texture(5)]],
                       texture2d<float> historyGI [[texture(6)]],
                       texture2d<float> historyVis [[texture(7)]],
                       texture2d<float> historyRefl [[texture(8)]],
                       texture2d<float, access::read> motion [[texture(9)]],
                       uint2 tid [[thread_position_in_grid]])
{
	const uint2 extent(bounceOut.get_width(), bounceOut.get_height());
	if(any(tid >= extent)) return;
	float2 size(depth.get_width(), depth.get_height());
	uint2 pixel = min(uint2((float2(tid) + .5f) * size / float2(extent)), uint2(size) - 1);
	float2 dz = depth.read(pixel).rg;
	float z = dz.x;
	if(z <= 0.f || z > 12000.f)
	{
		bounceOut.write(float4(0.f, 0.f, 0.f, 1.f), tid);
		visibilityOut.write(float4(1.f, 1.f, 0.f, 0.f), tid);
		reflectionOut.write(float4(0.f), tid);
		return;
	}
	float3 p = float3((float2(pixel) + .5f - size * .5f) * z / f.eye.x, z);
	float3 n = normal.read(pixel).xyz;
	n = length_squared(n) > .0001f ? normalize(n) : float3(0, 0, -1);
	uint cls = uint(round(dz.y));
	float seed = noise(float2(tid) + f.eye.y * 11.13f);
	float3 origin = p + n * (cls == 4 ? 2.f : 1.f + z * .0015f);
	if(cls == 4)
		origin = p + normalize(f.up.xyz) * (1.5f + z * .0015f);
	float3 sunDirection = toSun(f, p);
	if(cls == 3)
		origin = p + sunDirection * 3.f;

	intersector<triangle_data> test;
	test.assume_geometry_type(geometry_type::triangle);
	test.accept_any_intersection(true);
	float sunVisibility = 1.f;
	if((f.controls.x & 1u) && (cls == 3 || dot(n, f.sun.xyz) > -.05f))
	{
		const uint shadowRays = max(f.controls.y, 1u);
		float hits = 0.f;
		float phi0 = seed * 6.2831853f;
		for(uint i = 0; i < shadowRays; ++i)
		{
			float u = (float(i) + fract(seed + float(i) * .56984029f)) / float(shadowRays);
			float phi = phi0 + 6.2831853f * float(i) / float(shadowRays);
			float3 side = basisSide(sunDirection, phi);
			float radius = f.sunColor.w * sqrt(u);
			float3 direction = normalize(sunDirection + side * radius);
			hits += occluded(geometry, origin, direction, 100000.f) ? 1.f : 0.f;
		}
		sunVisibility = 1.f - hits / float(shadowRays);
	}

	int lightIndex = -1;
	float influence = .02f;
	float pointVisibility = 1.f;
	for(int i = 0; i < int(f.eye.z); ++i)
	{
		float3 delta = f.lights[i].xyz - p;
		float weight = 1.f - dot(delta, delta) / max(1.f, f.lights[i].w * f.lights[i].w);
		if(weight > influence) { lightIndex = i; influence = weight; }
	}
	if(lightIndex >= 0)
	{
		float3 delta = f.lights[lightIndex].xyz - origin;
		float distance = length(delta);
		if(distance > 16.f && occluded(geometry, origin, delta / distance, distance - 9.f))
			pointVisibility = .14f;
	}


	float ao = 1.f;
	if((f.controls.x & 2u) && f.controls.z > 0)
	{
		float occ = 0.f;
		for(uint i = 0; i < f.controls.z; ++i)
		{
			float3 direction = cosineDirection(n, seed, i);
			ray sample(origin, direction, 2.f, max(f.trace.x, 1.f));
			test.accept_any_intersection(false);
			auto hit = test.intersect(sample, geometry);
			if(hit.type != intersection_type::none)
				occ += 1.f - hit.distance / max(f.trace.x, 1.f);
			test.accept_any_intersection(true);
		}
		ao = 1.f - occ / float(f.controls.z);
	}

	float3 bounce = float3(0.f);
	if((f.controls.x & 4u) && f.controls.w > 0)
	{
		for(uint i = 0; i < f.controls.w; ++i)
		{
			float3 direction = cosineDirection(n, seed + .37f, i);
			test.accept_any_intersection(false);
			ray sample(origin, direction, 2.f, max(f.trace.y, 1.f));
			auto hit = test.intersect(sample, geometry);
			if(hit.type == intersection_type::triangle)
			{
				float3 q = origin + direction * hit.distance;
				float3 hn = triangleNormal(vertices, hit.primitive_id);
				if(dot(hn, direction) > 0.f) hn = -hn;
				float3 albedo = surfaceColor(vertices, depth, color, f, q, hit.primitive_id);
				float fade = 1.f - smoothstep(f.trace.y * .2f, f.trace.y, hit.distance);
				bounce += albedo * sunlit(geometry, vertices, f, q, hit.primitive_id) * fade;
			}
			test.accept_any_intersection(true);
		}
		bounce /= float(f.controls.w);
	}

	float3 reflected = float3(0.f);
	float reflectionHit = 0.f;
	if((f.controls.x & 8u) && cls == 4)
	{
		float3 up = normalize(f.up.xyz);
		float3 rn = normalize(mix(n, up, .52f));
		float3 direction = reflect(normalize(p), rn);
		float upDot = dot(direction, up);
		if(upDot < .02f) direction = normalize(direction + up * (.02f - upDot));
		float3 sky = mix(f.skyHorizon.rgb, f.skyZenith.rgb, sqrt(clamp(dot(direction, up), 0.f, 1.f)));
		test.accept_any_intersection(false);
		ray sample(origin, direction, 2.f, max(f.trace.z, 1.f));
		auto hit = test.intersect(sample, geometry);
		if(hit.type == intersection_type::triangle)
		{
			float3 q = origin + direction * hit.distance;
			float3 albedo = surfaceColor(vertices, depth, color, f, q, hit.primitive_id);
			float3 lit = sunlit(geometry, vertices, f, q, hit.primitive_id);
			float far = smoothstep(.7f, 1.f, hit.distance / max(f.trace.z, 1.f));
			reflected = mix(albedo * (.45f * f.skyZenith.w + .6f * lit), sky, far);
			reflectionHit = 1.f - far;
		}
		else
			reflected = sky;
	}
	// Accumulate the unfiltered estimates. Motion in VCMI excludes camera motion.
	if(f.trace.w > 0.f)
	{
		float4 a = f.camera, b = f.previous;
		float3 eyeSpace = float3(p.x, -p.y * a.x - p.z * a.y, p.y * a.y - p.z * a.x);
		float3 world = rotateView(f.eyeDelta.xyz + rotateView(eyeSpace, -a.w), b.w);
		float3 prev = float3(world.x, -world.y * b.x + world.z * b.y, -world.y * b.y - world.z * b.x);
		float2 uv = (float2(pixel) + .5f) / size;
		float2 puv = prev.xy / max(prev.z, 1.f) * b.z / size + .5f + motion.read(pixel).xy;
		if(prev.z > 1.f && all(puv > 0.f) && all(puv < 1.f))
		{
			constexpr sampler lin(coord::normalized, address::clamp_to_edge, filter::linear);
			constexpr sampler nearest(coord::normalized, address::clamp_to_edge, filter::nearest);
			float4 hv = historyVis.sample(lin, puv), hg = historyGI.sample(lin, puv), hr = historyRefl.sample(lin, puv);
			bool nearWater = cls == 4;
			for(int j = 0; j < 4 && !nearWater; ++j)
			{
				int2 stepXY = j < 2 ? int2(j ? 1 : -1, 0) : int2(0, j == 2 ? -1 : 1);
				uint2 q = uint2(clamp(int2(pixel) + stepXY * int2(size / float2(extent)), int2(0), int2(size) - 1));
				nearWater = round(depth.read(q).y) == 4.f;
			}
			float tol = nearWater ? .15f : .09f;
			float dzRel = abs(hv.z - z) / z;
			if(dzRel > tol)
			{
				float4 candidate = historyVis.sample(nearest, puv);
				float err = abs(candidate.z - z) / z;
				if(err < dzRel)
				{
					dzRel = err;
					hv = candidate;
					hg = historyGI.sample(nearest, puv);
					hr = historyRefl.sample(nearest, puv);
				}
			}
			if(hv.z > 0.f && dzRel < tol * 2.f)
			{
				float speed = length((puv - uv) * size);
				float calm = mix(min(f.trace.w, .07f), f.trace.w, smoothstep(.25f, 1.5f, speed));
				float ramp = smoothstep(tol * .55f, tol * 2.f, dzRel);
				float w = mix(calm, .60f, ramp);
				float wr = cls == 4 ? mix(min(calm, .06f), .65f, ramp) : w;
				sunVisibility = mix(hv.x, sunVisibility, w);
				bounce = mix(hg.rgb, bounce, w);
				ao = mix(hg.a, ao, w);
				reflected = mix(hr.rgb, reflected, wr);
				reflectionHit = mix(hr.a, reflectionHit, wr);
			}
		}
	}
	visibilityOut.write(float4(sunVisibility, pointVisibility, z, float(lightIndex + 1)), tid);
	bounceOut.write(float4(bounce, ao), tid);
	reflectionOut.write(float4(reflected, reflectionHit), tid);
}

kernel void denoise(texture2d<float, access::read> sourceBounce [[texture(0)]],
					texture2d<float, access::read> sourceVisibility [[texture(1)]],
					texture2d<float, access::read> sourceReflection [[texture(2)]],
					texture2d<float, access::read> depth [[texture(3)]],
					texture2d<float, access::read> normal [[texture(4)]],
					texture2d<float, access::write> bounceOut [[texture(5)]],
					texture2d<float, access::write> visibilityOut [[texture(6)]],
					texture2d<float, access::write> reflectionOut [[texture(7)]],
					uint2 tid [[thread_position_in_grid]])
{
	uint2 extent(bounceOut.get_width(), bounceOut.get_height());
	if(any(tid >= extent)) return;
	float2 scale = float2(depth.get_width(), depth.get_height()) / float2(extent);
	uint2 centerPixel = min(uint2((float2(tid) + .5f) * scale), uint2(depth.get_width(), depth.get_height()) - 1);
	float2 dz = depth.read(centerPixel).rg;
	float z = dz.x;
	if(z <= 0.f)
	{
		bounceOut.write(float4(0.f, 0.f, 0.f, 1.f), tid);
		visibilityOut.write(float4(1.f, 1.f, 0.f, 0.f), tid);
		reflectionOut.write(float4(0.f), tid);
		return;
	}
	uint cls = uint(round(dz.y));
	float3 n = normal.read(centerPixel).xyz;
	n = length_squared(n) > .0001f ? normalize(n) : float3(0, 0, -1);
	float4 centerBounce = sourceBounce.read(tid);
	float4 centerVisibility = sourceVisibility.read(tid);
	float4 centerReflection = sourceReflection.read(tid);
	float weights[3] = { .5f, 1.f, .5f };
	float sumSun = 0.f, sumPoint = 0.f, sumAO = 0.f;
	float3 sumBounce = float3(0.f), sumReflection = float3(0.f);
	float wSun = 0.f, wBounce = 0.f, wReflection = 0.f, sumReflectHit = 0.f;
	for(int oy = -1; oy <= 1; ++oy)
	{
		for(int ox = -1; ox <= 1; ++ox)
		{
			uint2 q = uint2(clamp(int2(tid) + int2(ox, oy), int2(0), int2(extent) - 1));
			uint2 qp = min(uint2((float2(q) + .5f) * scale), uint2(depth.get_width(), depth.get_height()) - 1);
			float2 qdz = depth.read(qp).rg;
			if(qdz.x <= 0.f) continue;
			uint qclass = uint(round(qdz.y));
			bool bothWater = cls == 4u && qclass == 4u;
			float dzWeight = exp(-pow(abs(qdz.x - z) / max(z, 1.f), 2.f) * (bothWater ? 250.f : 600.f));
			float3 qn = normal.read(qp).xyz;
			qn = length_squared(qn) > .0001f ? normalize(qn) : float3(0, 0, -1);
			float normalWeight = bothWater ? 1.f : pow(max(dot(n, qn), 0.f), 4.f);
			float spatial = weights[ox + 1] * weights[oy + 1];
			float classSun = qclass == cls ? 1.f : (((cls == 4u) != (qclass == 4u)) ? .15f : .25f);
			float ws = spatial * dzWeight * (bothWater ? 1.f : mix(.35f, 1.f, normalWeight)) * classSun;
			float4 v = sourceVisibility.read(q);
			sumSun += v.x * ws;
			sumPoint += v.y * ws;
			wSun += ws;
			float classBounce = qclass == cls ? 1.f : .10f;
			float wb = spatial * dzWeight * normalWeight * classBounce;
			float4 b = sourceBounce.read(q);
			sumBounce += b.rgb * wb;
			sumAO += b.a * wb;
			wBounce += wb;
			if(bothWater)
			{
				float wr = spatial * dzWeight;
				float4 r = sourceReflection.read(q);
				sumReflection += r.rgb * wr;
				sumReflectHit += r.a * wr;
				wReflection += wr;
			}
		}
	}
	bounceOut.write(float4(wBounce > 1e-5f ? sumBounce / wBounce : centerBounce.rgb,
							wBounce > 1e-5f ? sumAO / wBounce : centerBounce.a), tid);
	visibilityOut.write(float4(wSun > 1e-5f ? sumSun / wSun : centerVisibility.x,
							   wSun > 1e-5f ? sumPoint / wSun : centerVisibility.y,
							   z, centerVisibility.w), tid);
	reflectionOut.write(cls == 4u && wReflection > 1e-5f
						? float4(sumReflection / wReflection, sumReflectHit / wReflection)
						: centerReflection, tid);
}
)MSL";
}
