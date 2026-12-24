// DX12: the eye gets used to how bright the frame is. First the brightness of 8 by 8 parts of it, then with LAST the
// exposure for the next frame. As bloom_luminance_1.ps to 3.
#include "r5\post.h"

static const float	BRIGHTEST	= 0.25;	// how bright all of the frame may be, as a share of middle_gray
static const float	BURNT		= 0.6;	// more than this is white anyway

#ifndef LAST
[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	// a sample in the corner of four pixels is their average
	const uint count	= GLOW_SIZE / 8 / 2;
	float sum = 0;
	for (uint y = 0; y < count; ++y)
		for (uint x = 0; x < count; ++x)
			sum	+= dot(glow.SampleLevel(linear_clamp, (id.xy * count * 2 + uint2(x, y) * 2 + 1.0) / GLOW_SIZE, 0).rgb,
				float3(0.3, 0.38, 0.22) * HDR);
	luminance_out[id.xy]	= sum / (count * count);
}
#else
[RootSignature(ROOT)]
[numthreads(1, 1, 1)]
void main()
{
	// to most of what it sees: a window in a dark room counts by its size, not by how bright it is
	float sum = 0, all = 0;
	for (uint i = 0; i < 64; ++i)
	{
		const float found	= luminance[uint2(i % 8, i / 8)];
		sum	+= log(found + 0.002);
		all	+= min(found, BURNT) * min(found, BURNT);	// what is bright counts for more
	}
	const float known	= exposure[uint2(0, 0)];
	// but the whole does not get so bright that over a dark land the sky burns out
	const float wanted	= min(middle_gray / (exp(sum / 64) * adapts + low_luminance),
		known * middle_gray * BRIGHTEST / max(sqrt(all / 64), 0.0001));
	exposure[uint2(0, 0)]	= clamp(lerp(known, wanted, adaptation), 1.0 / 128, 20);
}
#endif
