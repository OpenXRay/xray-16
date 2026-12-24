// DX12: what is bright in the frame, small, for the glow. In alpha how much of it will glow. As bloom_build.ps, but out
// of the smooth picture: in the scene, that is shifted in every frame, a thin lamp lies now under a sample and now
// between them, and its glow would tremble.
#include "r5\post.h"
#include "r5\tone.h"

// How bright it is there, not the colour that get_pressed made of it: the eye measures by this. The sky was never
// pressed.
float3 get_light(float2 place)
{
	const float3 color	= image.SampleLevel(linear_clamp, place, 0).rgb;
	return position.SampleLevel(point_clamp, place, 0).z > 0 ? get_unpressed(color) : color;
}

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	const float2 place	= float2(id.xy) / GLOW_SIZE + 0.5 / size;
	const float step	= 0.5 / GLOW_SIZE;
	float3 sum = 0;
	for (uint i = 0; i < 4; ++i)
		sum	+= saturate(get_light(place + step * float2(i & 1, i >> 1)) / HDR);
	sum		/= 8;
	glow_out[id.xy]	= saturate(float4(sum, dot(sum, 1) - threshold));
}
