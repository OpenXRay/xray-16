// DX12: blurs the glow along x, and with DOWN along y. As bloom_filter.ps: every sample lies between two pixels.
#include "r5\post.h"

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	const float2 place	= (id.xy + 0.5) / GLOW_SIZE;
#ifdef DOWN
#define FROM	glow_between
	const float2 way	= float2(0, 1.0 / GLOW_SIZE);
	const float4 near	= weights[2], far = weights[3];
#else
#define FROM	glow
	const float2 way	= float2(1.0 / GLOW_SIZE, 0);
	const float4 near	= weights[0], far = weights[1];
#endif
	const float steps[7]	= { near.x, near.y, near.z, near.w, far.x, far.y, far.z };
	float4 sum	= FROM.SampleLevel(linear_clamp, place, 0) * far.w;
	for (uint i = 0; i < 7; ++i)
	{
		const float2 away	= way * (1.5 + i * 2);
		sum	+= (FROM.SampleLevel(linear_clamp, place - away, 0) + FROM.SampleLevel(linear_clamp, place + away, 0)) *
			steps[i];
	}
#ifdef DOWN
	glow_out[id.xy]			= saturate(sum);
#else
	glow_between_out[id.xy]	= saturate(sum);
#endif
}
