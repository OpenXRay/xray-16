// DX12: adds what is seen in a mirror to what was seen there in the last frames, as far as it still looks like that
// now.
#include "r5\bounce.h"

static const float	NEW	= 0.15;	// share of this frame

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	const float2 size	= get_size();
	if (any(id.xy >= uint2(size)))
		return;
	const float4 now	= mirror[id.xy];
	float3 result		= now.rgb;
	float distance		= 0;
	if (now.a > 0)
	{
		const shining s		= get_shining(id.xy, size);
		const float3 p		= s.position;
		distance			= length(p - eye);

		// what the neighbours see: a reflection moves with the eye, the old one may not stand out of it
		float3 low = now.rgb, high = now.rgb, sum = now.rgb;
		float count = 1;
		for (int y = -1; y <= 1; ++y)
			for (int x = -1; x <= 1; ++x)
			{
				const int2 other	= int2(id.xy) + int2(x, y);
				if ((!x && !y) || any(other < 0) || any(other >= int2(size)))
					continue;
				const float4 near	= mirror[other];
				if (near.a <= 0)
					continue;
				low		= min(low, near.rgb);
				high	= max(high, near.rgb);
				sum		+= near.rgb;
				++count;
			}

		float2 place;
		float expected;
		const bool is_found	= find_motion(id.xy, p, size, place, expected);
		const int2 pixel	= int2(place * size);
		const bool seen		= is_found && all(place >= 0) && all(place < 1);
		const float4 before	= seen ? mirror_history[pixel] : 0;
		if (seen && abs(before.a - expected) < 0.03 + expected * 0.02)
			// what is rough blurs it anyway
			result	= lerp(clamp(before.rgb, low, high), lerp(now.rgb, sum / count, saturate(s.rough * 4)), NEW);
		else
			result	= sum / count;
	}
	mirror_history_out[id.xy]	= float4(result, distance);
	mirror_finished_out[id.xy]	= float4(result, now.a);
}
