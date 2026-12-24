// DX12: spreads the light over the surface. Several passes, each with steps twice as wide (layer), from b to a and back
// (BACK). The last two only where it is dark: there the few rays that found something leave spots.
#include "r5\bounce.h"

#ifdef BACK
#	define input	bounce_a
#	define output	bounce_b_out
#	define way_in	way_a
#	define way_out	way_b_out
#else
#	define input	bounce_b
#	define output	bounce_a_out
#	define way_in	way_b
#	define way_out	way_a_out
#endif

static const uint	WIDE	= 4;	// the first of the last two
static const float	DARK	= 0.04;

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= extent))
		return;
	const int2 pixel	= get_pixel(id.xy);
	const float4 centre	= input[id.xy];
	output[id.xy]		= centre;
	way_out[id.xy]		= way_in[id.xy];
	const float much	= layer < WIDE ? 1 : saturate(2 - dot(centre.rgb, 0.3333) / DARK);
	if (depth[pixel] >= 1 || much <= 0)
		return;

	static const float	KERNEL[3]	= { 0.375, 0.25, 0.0625 };
	const float2 size	= get_size();
	const float3 p		= get_position(pixel, size);
	const float3 normal	= get_normal(p, pixel, size);
	const int step		= 1 << layer;
	const float metres	= pixel_size * length(eye - p) * 2 * step;
	const float thickness	= 0.03 + metres * 0.5;
	const bool rough	= is_rough(p, normal, pixel, size);

	float3 sum		= centre.rgb * KERNEL[0] * KERNEL[0];
	float4 ways		= way_in[id.xy] * KERNEL[0] * KERNEL[0];
	float weight	= KERNEL[0] * KERNEL[0];
	for (int y = -2; y <= 2; ++y)
		for (int x = -2; x <= 2; ++x)
		{
			const int2 other	= int2(id.xy) + int2(x, y) * step;
			if ((!x && !y) || any(other < 0) || any(other >= int2(extent)) || depth[get_pixel(other)] >= 1)
				continue;
			const float3 way	= get_position(get_pixel(other), size) - p;
			// the floor of the next room lies in the same plane
			const float near	= rough ? 1 : saturate(2 - length(way) / (1 + metres * 4));
			const float w	= KERNEL[abs(x)] * KERNEL[abs(y)] * get_likeness(way, normal, rough, thickness) * near;
			sum		+= input[other].rgb * w;
			ways	+= way_in[other] * w;
			weight	+= w;
		}
	output[id.xy]	= float4(lerp(centre.rgb, sum / weight, much), centre.a);
	way_out[id.xy]	= lerp(way_in[id.xy], ways / weight, much);
}
