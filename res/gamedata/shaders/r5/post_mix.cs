// DX12: the finished picture. What combine_2_naa.ps and postprocess.ps did one after the other: the hot air that bends
// the view, the focus, the trace of what moves, the glow, then the effects that the game lays over all of it.
#include "r5\post.h"

static const float	SKY	= 0.0001;	// a distance below it

float get_blur(float distance)
{
	if (distance <= SKY)
		distance	= focus.w;
	const float away	= distance - focus.y;
	const float blur	= saturate(away / (focus.z - focus.y)) + saturate(away / (focus.x - focus.y));
	return blur * blur;
}

// The more a pixel differs from its neighbours, the more; but only as far as there is room between them and black or
// white.
float3 get_sharp(float2 place)
{
	const float4 found	= image.SampleLevel(linear_clamp, place, 0);
	const float3 c		= found.rgb;
	const float gathered	= saturate((found.a - 1) / 8);	// out of many frames: only that took something away
	if (sharpness * gathered <= 0)
		return c;
	const float3 a	= image.SampleLevel(linear_clamp, place - float2(1, 0) / window, 0).rgb;
	const float3 b	= image.SampleLevel(linear_clamp, place + float2(1, 0) / window, 0).rgb;
	const float3 d	= image.SampleLevel(linear_clamp, place - float2(0, 1) / window, 0).rgb;
	const float3 e	= image.SampleLevel(linear_clamp, place + float2(0, 1) / window, 0).rgb;
	const float3 low	= min(c, min(min(a, b), min(d, e)));
	const float3 high	= max(c, max(max(a, b), max(d, e)));
	const float3 room	= sqrt(saturate(min(low, 1 - high) / max(high, 0.001)));
	const float w	= -min(room.r, min(room.g, room.b)) * lerp(0.125, 0.2, sharpness) * gathered;
	return max((c + (a + b + d + e) * w) / (1 + 4 * w), 0);
}

float3 get_focused(float2 place)
{
	const float3 sharp	= get_sharp(place);
	const float2 scale	= 0.5 / float2(1024, 768) * focus_kernel *
		get_blur(position.SampleLevel(point_clamp, place, 0).z);
	if (all(scale * window < 0.5))	// every sample would fall into the same pixel
		return sharp;

	static const float2 disk[12]	= {
		float2(-0.326212, -0.405810), float2(-0.840144, -0.073580), float2(-0.695914, 0.457137),
			float2(-0.203345, 0.620716),
		float2(0.962340, -0.194983), float2(0.473434, -0.480026), float2(0.519456, 0.767022),
		float2(0.185461, -0.893124),
		float2(0.507431, 0.064425), float2(0.896420, 0.412458), float2(-0.321940, -0.932615),
		float2(-0.791559, -0.597710)
	};
	float3 sum	= sharp;
	float count	= 1;
	for (uint i = 0; i < 12; ++i)
	{
		const float2 other	= place + disk[i] * scale;
		// what is sharp does not flow into it
		const float share	= get_blur(position.SampleLevel(point_clamp, other, 0).z);
		sum		+= image.SampleLevel(point_clamp, other, 0).rgb * share;
		count	+= share;
	}
	return sum / count;
}

// How far what is seen there goes while the shutter is open, in parts of the screen.
float2 get_moved(float2 place)
{
	static const float LONGEST	= 0.06;		// in heights of the screen: a quick turn must not wipe the picture out
	const int2 pixel	= clamp(int2(place * size), 0, int2(size) - 1);
	const float2 way	= get_way(pixel, depth[pixel]);
	if (any(abs(way) > 1))					// it was behind the eye
		return 0;
	return way * min(mblur, LONGEST * size.y / max(length(way * size), 0.001));
}

float get_distance(float2 place)
{
	const float distance	= position.SampleLevel(point_clamp, place, 0).z;
	return distance > SKY ? distance : 1000000;
}

// What moves leaves a trace, as on film: half of it before the thing and half behind. What comes before this place
// covers it as far as that goes itself, past its own edge one sees as far as it goes: so the weapon in the hands stays
// sharp while the land turns behind it.
float3 get_mblur(float2 place, float3 sharp)
{
	static const uint STEPS	= 12;
	const float2 own	= get_moved(place);
	float2 way	= own;
	for (uint i = 0; i < 8; ++i)			// something may be passing by
	{
		float2 side;
		sincos(i * 0.7853982, side.y, side.x);
		const float2 other	= get_moved(place + side * (i & 1 ? 0.012 : 0.03) * size.y / size);
		way		= length(other * size) > length(way * size) ? other : way;
	}
	if (length(way * window) < 1)
		return sharp;

	const float distance	= get_distance(place);
	// grain instead of twelve pale copies
	const float start		= frac(52.9829189 * frac(dot(place * window, float2(0.06711056, 0.00583715))));
	float3 sum	= 0;
	for (uint k = 0; k < STEPS; ++k)
	{
		const float2 off	= way * ((k + start) / STEPS - 0.5);
		const float2 goes	= get_distance(place + off) < distance * 0.95 ? get_moved(place + off) : own;
		sum		+= length(off * window) <= length(goes * window) * 0.5 + 0.5 ?
			image.SampleLevel(linear_clamp, place + off, 0).rgb : sharp;
	}
	return sum / STEPS;
}

// What is brighter than white comes slowly up to it: a wall right before the torch, the sun, a flame keep their
// drawing.
float3 compress(float3 c)
{
	static const float KNEE	= 0.75;
	return select(c < KNEE, c, 1 - (1 - KNEE) * exp(-(c - KNEE) / (1 - KNEE)));
}

// As on film: what is darker than the middle gets darker still, what is brighter brighter, and the colours stay what
// they are.
float3 get_contrast(float3 c)
{
	static const float MIDDLE	= 0.3;
	static const float DARK		= 0.15;		// below it all gets darker alike: a night does not turn black
	static const float ABOVE	= 0.35;		// share of it over the middle: what is bright already must not burn out
	const float away	= (dot(c, 0.3333) + DARK) / (MIDDLE + DARK);
	return c * pow(away, (contrast - 1) * (away > 1 ? ABOVE : 1));
}

// A lamp, a window, the sky in a door: their light spreads around them, as in a lens and in the eye. What is only light
// does not.
float3 get_spread(float3 around)
{
	static const float BRIGHT	= 1;
	return max(around * HDR * 2 - BRIGHT, 0) * glow_share;		// post_bright.cs has halved it
}

float3 get_picture(float2 place)
{
	float hazy	= 0;
	if (has_distortion > 0)
	{
		const float3 bent	= distortion.SampleLevel(point_clamp, place, 0).xyz;
		const float2 other	= place + (bent.xy - 127.0 / 255) * 0.05;	// def_distort in common_defines.h
		hazy	= bent.z;
		// not from what stands in front of the hot air
		if (position.SampleLevel(point_clamp, other, 0).z + 0.001 >= position.SampleLevel(point_clamp, place, 0).z)
			place	= other;
	}
	const float4 light	= glow.SampleLevel(linear_clamp, place, 0);
	float3 seen			= get_focused(place);
	if (mblur > 0)
		seen	= get_mblur(place, seen);
	seen	= lerp(seen, light.rgb * HDR, hazy);
	if (has_drops)
	{
		// a drop is somewhere else in every frame, post_smooth.cs would leave a sixteenth of it. It was drawn shifted
		// as the scene
		const float4 rain	= drops.SampleLevel(linear_clamp, place + jitter / size, 0);
		seen	= seen * (1 - rain.a) + rain.rgb;
	}
	return compress(get_contrast(seen + light.rgb * light.a + get_spread(light.rgb)));
}

// The night vision, an anomaly: only how bright it is counts, the colours are those of the map. As postprocess_cm.ps.
float3 get_mapped(float3 c)
{
	const float2 place	= float2(dot(c, 0.3333), 0.5);
	const float3 first	= pictures[cm_pictures.x].SampleLevel(linear_clamp, place, 0).rgb;
	const float3 second	= pictures[cm_pictures.y].SampleLevel(linear_clamp, place, 0).rgb;
	return lerp(c, lerp(first, second, cm_interpolate), cm_influence);
}

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= uint2(window)))
		return;
	const float2 part	= id.xy / window;		// of the frame
	float3 picture		= get_picture(first_place.xy + part * first_place.zw);
	if (is_double > 0)
		picture	= (picture + get_picture(second_place.xy + part * second_place.zw)) * 0.5;
	if (cm_influence > 0)
		picture	= get_mapped(picture);

	picture	= lerp(dot(picture, gray.rgb), picture, gray.w);
	if (color.w < 1)
		picture	= lerp(picture * noise.SampleLevel(linear_wrap, noise_place.xy + part * noise_place.zw,
			noise_level).rgb * 2, picture, color.w);
	finished[id.xy]	= float4(saturate((picture * color.rgb + brightness.rgb) * 2), 1);
}
