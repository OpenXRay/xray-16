// DX12: from every second pixel to all of them, each takes from those around that lie on its surface. Here the light
// gets the shape of the things: it comes from a side, so the bumps have a bright one and a dark one also in the shadow,
// and what stands close by takes its part.
#include "r5\found.h"

static const float	REACH		= 0.8;	// metres, what is farther the light from around knows of already
static const uint	NEAR_RAYS	= 1;		// the smoothing of the frame gathers sixteen of them

// How much more or less comes to the bumps than to the flat surface that the light was gathered for. The mean way of
// light that comes from all sides alike is two thirds long and stands upright; the longer it is, the more the light
// comes from one side.
float get_relief(float4 ways, float3 flat, float3 bumps)
{
	const float3 way	= ways.xyz / max(ways.w, 0.00001);
	const float even	= lerp(1, 0.2, saturate((length(way) - 0.667) * 3));
	return clamp((even + 1.5 * dot(bumps, way)) / max(even + 1.5 * dot(flat, way), 0.25), 0.15, 2);
}

// The light from around has a gloss as well, on the side that it comes from: what comes from all sides alike lies
// evenly on everything, what comes through a door draws the edges and the rust.
float get_sheen(float4 ways, float3 bumps, float3 look, float rough)
{
	const float3 way	= ways.xyz / max(ways.w, 0.00001);
	const float aslant	= saturate((length(way) - 0.667) * 3);
	const float sharp	= lerp(2, clamp(2 / pow(rough, 4), 3, 40), aslant);
	const float3 middle	= normalize(normalize(way + bumps * 0.0001) - look);
	return pow(saturate(dot(bumps, middle)), sharp) * (sharp + 2) / 6 * lerp(0.2, 1, aslant);
}

float get_open(float3 p, float3 flat, float3 bumps)
{
	const float3 origin	= get_origin(p, flat);
	float open = 0;
	for (uint i = 0; i < NEAR_RAYS; ++i)
	{
		float3 way	= get_way(bumps);
		const float inside	= dot(way, flat);
		if (inside < 0.02)	// a bump must not send it into the surface
			way	= normalize(way + flat * (0.02 - inside));
		const float away	= trace(origin, way, REACH);
		open	+= away > 0 ? away / REACH * 0.8 : 1;	// what is close is not black
	}
	return open / NEAR_RAYS;
}

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	const float2 size	= get_size();
	if (any(id.xy >= uint2(size)))
		return;
	if (depth[id.xy] >= 1)
	{
		bounce_out[id.xy]	= float4(0, 0, 0, 1);
		return;
	}
	const float3 p		= get_position(id.xy, size);
	const float3 normal	= get_normal(p, id.xy, size);
	const float thickness	= 0.03 + pixel_size * length(eye - p) * 2;
	const bool rough	= is_rough(p, normal, id.xy, size);

	float3 sum = 0;
	float4 ways = 0;
	float weight = 0;
	const int2 middle	= int2(id.xy) / 2;
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x)
		{
			const int2 other	= middle + int2(x, y);
			if (any(other < 0) || any(other >= int2(extent)) || depth[get_pixel(other)] >= 1)
				continue;
			const float2 way	= float2(get_pixel(other) - int2(id.xy));
			const float w	= exp(-0.35 * dot(way, way)) *
				(get_likeness(get_position(get_pixel(other), size) - p, normal, rough, thickness) + 0.0001);
			sum		+= bounce_b[other].rgb * w;
			ways	+= way_b[other] * w;
			weight	+= w;
		}
	sum	= weight > 0 ? sum / weight : 0;
	float sheen	= 0;
	if (!rough)
	{
		seed	= uint3(id.xy, frame);
		const float4 surface	= surface_in[id.xy];
		float3 bumps	= normalize(surface.xyz);
		bumps	-= normal * min(dot(bumps, normal) * 2, 0);		// the back of a leaf: it has the normal of its front
		sheen	= get_sheen(ways, bumps, normalize(p - eye), surface.w % 2);
		sum		*= get_relief(ways, normal, bumps) * (depth[id.xy] < HUD ? 1 : get_open(p, normal, bumps));
	}
	bounce_out[id.xy]	= float4(sum, sheen);
}
