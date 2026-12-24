// DX12: one picture out of many frames. The scene is drawn with another shift in each of them, CPostProcess::GetJitter,
// and here comes together what lies between the pixels: edges without stairs, leaves and grass that do not flicker.
#include "r5\post.h"

static const float	MAX_FRAMES	= 16;		// that a pixel remembers
static const float	HUD_FRAMES	= 3;		// the hands never stand still, if nobody tells how they move
// a place that nothing is known of has had few rays by now, its neighbours help: all of it is narrow
static const float	REVEALED	= 0.7;

// Brightness and two differences of colours: what is near in these is near for the eye.
float3 to_ycocg(float3 c)
{
	return float3(dot(c, float3(0.25, 0.5, 0.25)), dot(c, float3(0.5, 0, -0.5)), dot(c, float3(-0.25, 0.5, -0.25)));
}

float3 from_ycocg(float3 c)
{
	return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

// Something has come here since the last frame, or gone from here: nothing around was as far from the eye as this is
// now. A twig thinner than a pixel is not meant, it is there in one frame and between the pixels in the other: this one
// needs company.
bool is_new(int2 pixel, float2 place)
{
	const float3 world	= get_world(pixel, depth[pixel]);
	const float now		= length(world - eye);
	float3 found;
	const bool is_found	= find_motion(pixel, depth[pixel], found);
	const float expected	= !is_found ? length(world - eye_previous) : depth[pixel] < HUD ? now : found.z;
	const int2 centre	= int2(place * size);
	float low	= 1e9;
	float high	= 0;
	uint company	= 0;
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x)
		{
			const float before	= history_distance[clamp(centre + int2(x, y), 0, int2(size) - 1)];
			low		= min(low, before);
			high	= max(high, before);
			const int2 other	= clamp(pixel + int2(x, y), 0, int2(size) - 1);
			company	+= abs(length(get_world(other, depth[other]) - eye) - now) < now * 0.05;
		}
	return company > 3 && (expected < low * 0.93 - 0.05 || expected > high * 1.07 + 0.05);
}

// Catmull-Rom out of five samples: a picture that is taken from between the pixels again and again must not get
// blurred.
float4 get_between(Texture2D<float4> from, float2 place, float2 pixels)
{
	const float2 at		= place * pixels;
	const float2 centre	= floor(at - 0.5) + 0.5;
	const float2 f		= at - centre;
	const float2 w0		= f * (-0.5 + f * (1 - 0.5 * f));
	const float2 w1		= 1 + f * f * (-2.5 + 1.5 * f);
	const float2 w2		= f * (0.5 + f * (2 - 1.5 * f));
	const float2 w3		= f * f * (-0.5 + 0.5 * f);
	const float2 w12	= w1 + w2;
	const float2 p0		= (centre - 1) / pixels;
	const float2 p12	= (centre + w2 / w12) / pixels;
	const float2 p3		= (centre + 2) / pixels;
	float4 sum	= float4(from.SampleLevel(linear_clamp, float2(p12.x, p12.y), 0).rgb, 1) * w12.x * w12.y;
	sum	+= float4(from.SampleLevel(linear_clamp, float2(p12.x, p0.y), 0).rgb, 1) * w12.x * w0.y;
	sum	+= float4(from.SampleLevel(linear_clamp, float2(p0.x, p12.y), 0).rgb, 1) * w0.x * w12.y;
	sum	+= float4(from.SampleLevel(linear_clamp, float2(p3.x, p12.y), 0).rgb, 1) * w3.x * w12.y;
	sum	+= float4(from.SampleLevel(linear_clamp, float2(p12.x, p3.y), 0).rgb, 1) * w12.x * w3.y;
	return float4(max(sum.rgb / sum.w, 0), from.SampleLevel(linear_clamp, place, 0).a);
}

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= uint2(window)))
		return;
	// where the middle of this pixel lies among those of the scene, and which of them was really taken next to it
	const float2 at		= (id.xy + 0.5) / window * size;
	const int2 pixel	= clamp(int2(at + jitter), 0, int2(size) - 1);
	if (!is_smooth)
	{
		history_out[id.xy]	= float4(get_between(rough, at / size, size).rgb, 1);
		return;
	}

	float3 now		= 0;
	float weights	= 0;
	float3 mean		= 0;
	float3 squares	= 0;
	float nearest	= 2;
	uint hands		= 0;
	int2 front		= pixel;	// an edge goes along with what is before it
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x)
		{
			const int2 other	= clamp(pixel + int2(x, y), 0, int2(size) - 1);
			const float3 c		= to_ycocg(rough[other].rgb);
			const float distance	= depth[other];
			const bool in_hands	= distance < HUD && !has_motion;	// CRender::rmNear does not shift them then
			// from here to where that one was taken, in pixels of the window
			const float2 off	= (other + 0.5 - (in_hands ? float2(0, 0) : jitter) - at) * window / size;
			hands	+= in_hands;
			const float w		= exp(-2.29 * dot(off, off));
			now		+= c * w;
			weights	+= w;
			mean	+= c;
			squares	+= c * c;
			if (distance < nearest)
			{
				nearest	= distance;
				front	= other;
			}
		}
	// only the edge of the hands needs its neighbours
	now		= hands == 9 ? to_ycocg(get_between(rough, at / size, size).rgb) : now / max(weights, 0.0001);
	// in a bigger window there is not in every frame something new for every pixel
	const float brings	= hands == 9 ? 1 : saturate(weights);
	mean	/= 9;

	// what the scene shows here in this frame alone: rather soft than in steps
	const bool is_bigger	= any(window > size) && !hands;
	const float3 alone	= is_bigger ? to_ycocg(get_between(rough, (at + jitter) / size, size).rgb) : now;

	const float2 way	= get_way(front, nearest);
	const float2 place	= at / size - way;
	float frames	= 1;
	if (!is_fresh && all(place > 0) && all(place < 1) && !is_new(pixel, place))
	{
		const float4 before	= get_between(history, place, window);
		// what the neighbours do not know of is gone from here by now
		const float3 spread	= sqrt(max(squares / 9 - mean * mean, 0)) * 1.25 + 0.002;
		const float3 old	= to_ycocg(before.rgb);
		const float3 off	= abs(old - mean) / spread;
		const float outside	= max(max(off.x, off.y), max(off.z, 1));
		const float3 kept	= mean + (old - mean) / outside;
		frames	= min(before.a + brings, nearest < HUD && !has_motion ? HUD_FRAMES : MAX_FRAMES);
		now		= lerp(kept, now, brings / frames);
		// a man who moves: the old picture does not fit any more, and new points of the scene fall only into some of
		// the pixels
		if (is_bigger)
		{
			const float doubt	= smoothstep(1.5, 3, outside);
			now		= lerp(now, alone, doubt * 0.6);
			frames	= lerp(frames, 1, doubt);
		}
	}
	else
		now		= hands ? alone : lerp(alone, mean, REVEALED);
	history_out[id.xy]	= float4(max(from_ycocg(now), 0), frames);
}
