// DX12: adds what the rays found in this frame to what they found before at the same place in the world.
#include "r5\bounce.h"

static const float	FRAMES		= 24;	// of memory
static const float	FRAMES_DARK	= 96;	// in a dark place: only a few rays find the light that comes there
static const float	DARK		= 0.01;

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= extent))
		return;
	const int2 pixel	= get_pixel(id.xy);
	const bool turn		= is_turn(id.xy);
	float4 result		= bounce_a[id.xy];
	float4 way			= way_a[id.xy];
	if (!turn)	// what the four beside it have found, it is only for a place that nothing is known of
	{
		const int2 around[4]	= { id.xy + uint2(1, 0), id.xy + uint2(0, 1), max(int2(id.xy) - int2(1, 0), 0),
			max(int2(id.xy) - int2(0, 1), 0) };
		for (int i = 0; i < 4; ++i)
		{
			result	+= bounce_a[around[i]];
			way		+= way_a[around[i]];
		}
	}
	way		/= max(result.a, 1);
	result	= float4(result.rgb / max(result.a, 1), 1);
	float distance		= 0;
	if (depth[pixel] < 1)
	{
		const float3 p		= get_position(pixel, get_size());
		distance			= length(p - eye);
		float2 place;
		float expected;
		const bool is_found	= find_motion(pixel, p, get_size(), place, expected);
		place				= place * extent - 0.25;	// get_pixel takes the first of two
		const int2 corner	= int2(floor(place));
		const float2 part	= place - corner;
		float4 before = 0;
		float4 way_before = 0;
		float weight = 0;
		for (int i = 0; i < 4 && !is_fresh && is_found; ++i)
		{
			const int2 step		= int2(i & 1, i >> 1);
			const int2 other	= corner + step;
			if (any(other < 0) || any(other >= int2(extent)))
				continue;
			// another distance means that something else was seen there
			if (abs(history_distance[other] - expected) > 0.03 + expected * 0.02)
				continue;
			const float2 near	= select(step == 1, part, 1 - part);
			const float w		= near.x * near.y + 0.001;
			before	+= history[other] * w;
			way_before	+= way_history[other] * w;
			weight	+= w;
		}
		if (weight > 0)
		{
			before			/= weight;
			const float count	= min(before.a + 1,
				lerp(FRAMES_DARK, FRAMES, saturate(dot(before.rgb, 0.3333) / DARK)));
			result			= turn ? float4(lerp(before.rgb, result.rgb, 1 / count), count) : before;
			way_before		/= weight;
			way				= turn ? lerp(way_before, way, 1 / count) : way_before;
		}
	}
	history_out[id.xy]	= result;
	history_distance_out[id.xy]	= distance;
	bounce_b_out[id.xy]	= result;
	way_history_out[id.xy]	= way;
	way_b_out[id.xy]	= way;
}
