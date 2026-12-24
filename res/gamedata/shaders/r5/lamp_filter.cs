// DX12: takes the last grain out of the shadows of the lamps, along the surface. The longer a place has been seen, the
// less.
#include "r5\bounce.h"

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	const float2 size	= get_size();
	if (any(id.xy >= uint2(size)))
		return;
	const float4 centre	= lamp_history_now[id.xy];
	float3 sum		= centre.rgb;
	float weight	= 1;
	if (depth[id.xy] < 1)
	{
		const float3 p		= get_position(id.xy, size);
		const float3 normal	= get_normal(p, id.xy, size);
		const float frames	= uint(centre.a) % 16;
		const int step		= frames < 6 ? 3 : 1;
		const float thickness	= 0.02 + pixel_size * length(eye - p) * step * 2;
		const float strict	= sqrt(frames) * 1.5;
		for (int y = -2; y <= 2; ++y)
			for (int x = -2; x <= 2; ++x)
			{
				const int2 other	= int2(id.xy) + int2(x, y) * step;
				if ((!x && !y) || any(other < 0) || any(other >= int2(size)) || depth[other] >= 1)
					continue;
				const float4 near	= lamp_history_now[other];
				const float unlike	= abs(dot(near.rgb - centre.rgb, 0.3333));
				const float w		= exp(-0.25 * (x * x + y * y) - unlike * strict) *
					saturate(1 - abs(dot(get_position(other, size) - p, normal)) / thickness);
				sum		+= near.rgb * w;
				weight	+= w;
			}
	}
	lamp_share_out[id.xy]	= float4(sum / weight, 1);
}
