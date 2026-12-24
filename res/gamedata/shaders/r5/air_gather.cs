// DX12: the light in the air of this frame, smoothed with what is as far away beside it, joins that of the last frames.
#include "r5\bounce.h"

static const float	NEW	= 0.08;	// share of this frame

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= extent))
		return;
	const float far	= air[id.xy].a;
	const float2 size	= get_size();
	const float3 way	= normalize(get_way_from_eye(get_air_pixel(id.xy, size), size));
	float3 before;
	const bool is_known	= recall_air(way, far, before);
	const int reach	= is_known ? 2 : 4;
	// a single bright one says little, as long as there are no others
	const float doubt	= is_known ? 0 : 8 * pow(exposure[uint2(0, 0)], 2);
	float3 result	= 0;
	float3 squares	= 0;
	float weight	= 0;
	for (int y = -reach; y <= reach; ++y)
		for (int x = -reach; x <= reach; ++x)
		{
			const int2 other	= int2(id.xy) + int2(x, y);
			if (any(other < 0) || any(other >= int2(extent)))
				continue;
			const float4 near	= air[other];
			const float w		= exp(-1.6 * (x * x + y * y) / (reach * reach)) *
				saturate(1.1 - get_air_difference(far, near.a)) / (1 + doubt * dot(near.rgb, 0.3333));
			result	+= near.rgb * w;
			squares	+= near.rgb * near.rgb * w;
			weight	+= w;
		}
	result	/= weight;
	if (is_known)
	{
		// a beam that has swung away does not hang there any longer, nor the shadow of who has gone
		const float3 spread	= 4 * sqrt(max(squares / weight - result * result, 0));
		result	= lerp(clamp(before, result - spread, result + spread), result, NEW);
	}
	air_history_out[id.xy]	= float4(result, far);
}
