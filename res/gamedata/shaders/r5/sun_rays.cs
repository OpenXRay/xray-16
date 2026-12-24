// DX12: rays to the sun from every pixel of the frame, each to its own place on the disc of the sun.
// First one from every pixel. Then (MORE) the others, only where the first ones do not agree: there is the edge of a
// shadow.
#include "r5\bounce.h"

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= extent))
		return;
	const uint2 pixel	= id.xy;
#ifdef MORE
	const float2 known	= between_a[pixel];
	between_b_out[pixel]	= known;
	float width;
	if (source_size <= 0 || depth[pixel] >= 1 || !is_edge(between_a, pixel, width))
		return;
	float hidden = known.x, penumbra = known.y, traced = 1;
	const uint rays		= ray_count;
#else
	between_a_out[pixel]	= 0;
	if (depth[pixel] >= 1)	// sky
		return;
	float hidden = 0, penumbra = 0, traced = 0;
	const uint rays		= 1;
#endif

	const float2 size	= get_size();
	const float3 p		= get_position(pixel, size);
	float3 normal		= get_normal(p, pixel, size);
	if (dot(source, normal) < -0.1)	// its back is turned to the sun
	{
		// the normal that a leaf is lit by is that of the crown, not its own: there the light comes through
		if (dot(source, normalize(surface_in[pixel].xyz)) < 0.1)
		{
#ifndef MORE
			between_a_out[pixel]	= float2(1, 0);
#endif
			return;
		}
		normal	= -normal;
	}
	const float3 origin	= get_origin(p, normal);
	for (uint n = uint(traced); n < rays; ++n)
	{
		// when half of the rays agree, the rest are not needed
		if (n == RAYS / 2 && (hidden == 0 || hidden == n))
			break;
		const float hit	= trace(origin, normalize(source + get_place(n, pixel, source) * source_size), range,
			get_casters(pixel));
		++traced;
		hidden		+= hit > 0;
		penumbra	+= source_size * hit;
	}

	const float2 result	= float2(hidden / traced, hidden > 0 ? penumbra / hidden : 0);
#ifdef MORE
	between_b_out[pixel]	= result;
#else
	between_a_out[pixel]	= result;
#endif
}
