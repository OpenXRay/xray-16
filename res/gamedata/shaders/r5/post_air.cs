// DX12: lays the light in the air over the frame, before anything else is done to it.
#include "r5\post.h"
#include "r5\air.h"
#include "r5\tone.h"

static const float	BRIGHTEST	= 8;		// a single pixel with more would shine on in the frames that follow

// Out of the nearest pixels of the small picture, those that look through the same air as this one.
float3 get_air(int2 pixel)
{
	float2 small;
	air.GetDimensions(small.x, small.y);
	const float3 p		= get_world(pixel, depth[pixel]);
	const float far		= min(length(p - eye), AIR_RANGE);
	const float2 at		= (pixel + 0.5) / size * small - 0.5;
	const int2 middle	= int2(round(at));
	float4 sum	= 0;
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x)
		{
			const int2 other	= middle + int2(x, y);
			const float2 away	= other - at;
			const float4 near	= air[clamp(other, 0, int2(small) - 1)];
			const float unlike	= get_air_difference(far, near.a);
			sum	+= float4(near.rgb, 1) * exp(-1.5 * dot(away, away)) / (0.05 + unlike * unlike);
		}
	return sum.rgb / sum.w;
}

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= uint2(size)))
		return;
	// the shifted viewport leaves the last column and the last row empty
	const uint2 from	= is_smooth ? min(id.xy, uint2(size) - 2) : id.xy;
	float3 color	= min(drawn[from].rgb, BRIGHTEST);
	if (has_air)
		// it is brightness: added to the numbers of the picture it would be lost in the dark
		color	= get_pressed(sqrt(pow(get_unpressed(color), 2) + get_air(from) * pow(exposure[uint2(0, 0)], 2)));
	rough_out[id.xy]	= float4(color, 1);
	history_distance_out[id.xy]	= length(get_world(id.xy, depth[id.xy]) - eye);
}
