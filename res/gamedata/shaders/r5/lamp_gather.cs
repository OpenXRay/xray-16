// DX12: what is really there of the light of the lamps: this frame joins the last ones, as far as they saw the same
// place.
#include "r5\bounce.h"

static const float	FRAMES	= 15;	// of memory

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	const float2 size	= get_size();
	if (any(id.xy >= uint2(size)))
		return;
	float3 result	= lamp_share[id.xy].rgb;
	float frames	= 1;
	if (depth[id.xy] < 1)
	{
		const float3 p			= get_position(id.xy, size);
		const float distance	= length(p - eye);
		float3 mean = 0, squares = 0;
		float count = 0;
		for (int y = -3; y <= 3; ++y)
			for (int x = -3; x <= 3; ++x)
			{
				const int2 other	= clamp(int2(id.xy) + int2(x, y), 0, int2(size) - 1);
				if (abs(length(get_position(other, size) - eye) - distance) > distance * 0.03 + 0.03)
					continue;
				const float3 near	= lamp_share[other].rgb;
				mean	+= near;
				squares	+= near * near;
				++count;
			}
		mean	/= count;
		// where all of them say the same, it may still be chance: a light that one ray in fifty finds is nowhere in
		// most of the frames
		const float3 spread	= sqrt(max(squares / count - mean * mean, 0) + 1 / count) + 0.02;

		int2 pixel;
		if (was_seen(id.xy, p, size, pixel))
		{
			// somebody has moved, or the lamp: the neighbours know better than the past
			const float4 before	= lamp_history[pixel];
			frames	= min(uint(before.a) % 16 + 1, FRAMES);
			result	= lerp(clamp(before.rgb, mean - spread, mean + spread), result, 1 / frames);
		}
		else
		{
			result	= mean;
			frames	= 4;	// so many rays it got: lamp_rays
		}
	}
	lamp_history_out[id.xy]	= float4(result, frames + 16 * lamp_share[id.xy].a);
}
