// DX12: takes the grain out of a shadow. Two passes, across the penumbra and no wider, never over the edge of a
// surface. The first pass is for all, the second one brings the shadow of the sun (SUN) to its place.
#include "r5\rays.h"

#ifdef SUN
#	define SECOND_PASS
#	define input	between_a
#else
#	define input	between_b
#endif

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= extent))
		return;
	const int2 first	= int2(corner);
	const int2 last		= int2(corner + extent) - 1;	// what lies outside is of another lamp
	const int2 pixel	= first + int2(id.xy);
	const float2 centre	= input[pixel];
	float2 result		= centre;

	float width;
	if (source_size > 0 && depth[pixel] < 1 && is_edge(input, pixel, width))
	{
		const float2 size	= get_size();
		const float3 p		= get_position(pixel, size);
		const float3 normal	= get_normal(p, pixel, size);
		const float metres	= pixel_size * length(eye - p);
		const float radius	= clamp(width / metres, 1, MAX_RADIUS);
#ifdef SECOND_PASS
		const float step	= max(radius / 6, 1);
#else
		const float step	= max(radius / 2, 1);
#endif
		// what lies off the plane of this pixel by more than this is another surface
		const float thickness	= 0.02 + metres * step;

		float weight = 1;
		for (int y = -2; y <= 2; ++y)
			for (int x = -2; x <= 2; ++x)
			{
				if (!x && !y)
					continue;
				const int2 other	= int2(round(pixel + float2(x, y) * step));
				if (any(other < first) || any(other > last))
					continue;
				// by the distance in the world: on the ground seen aslant a pixel upwards is many times further than
				// one sideways
				const float3 way	= get_position(other, size) - p;
				const float off		= abs(dot(way, normal)) / thickness;
				const float w		= exp(-2 * dot(way, way) / (width * width)) * saturate(1 - off);
				result		+= input[other] * w;
				weight		+= w;
			}
		result		/= weight;
	}

#ifdef SUN
	shadow_out[pixel]	= result.x;
#else
	between_a_out[pixel]	= float2(result.x, centre.y);
#endif
}
