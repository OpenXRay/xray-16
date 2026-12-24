// DX12: the lamps, all of them at once. Their light on a pixel is summed up as if nothing stood in the way, that needs
// no ray and has no grain. Then one ray asks for one of them, the more it brings, the more often, whether it is hidden:
// so comes the share of the sum that is really there. lamp_gather and lamp_filter calm it.
#include "r5\found.h"

static const uint	RAYS_NEW	= 4;	// where nothing is known yet
// metres from the eye: his torch and the flash of his shot lie in the player's own body, it must not hide them
static const float	AT_HAND		= 1.5;

// The place on it that lies the nearest to where a mirror would show it: so a tube draws a line on a wet floor.
float3 get_mirrored(lamp l, float3 p, float3 way)
{
	const float3 from	= l.position - p;
	const float along	= dot(way, l.arm);
	return l.position + l.arm * clamp((dot(way, from) * along - dot(from, l.arm)) /
		max(dot(l.arm, l.arm) - along * along, 0.000001), -1, 1);
}

// What a lamp brings to the surface if nothing is before it, and what of that shines. The path goes to the nearest
// place on it.
float4 get_lamp_light(lamp l, float3 p, float3 path, float squared, float3 normal, float3 look, stuff s)
{
	const float3 side	= path / sqrt(max(squared, 0.0001));
	const float3 beam	= get_bright(get_beam(l, side, squared));
	const float wide	= (l.pattern == NO_PATTERN ? l.right.x : source_size) / sqrt(max(squared, 0.01));
	return float4(beam * pow(saturate(dot(normal, side)), s.falloff * 2),
		dot(beam, 0.3333) * get_shine(s, normal, look,
		any(l.arm != 0) ? normalize(get_mirrored(l, p, reflect(look, normal)) - p) : side, wide));
}

float get_weight(float4 light, stuff s)
{
	return dot(light.rgb, 0.3333) + light.a * dot(s.front, 0.3333) + 0.00001;
}

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	const float2 size	= get_size();
	if (any(id.xy >= uint2(size)))
		return;
	lamp_sum_out[id.xy]		= 0;
	lamp_share_out[id.xy]	= float4(1, 1, 1, 0);
	if (depth[id.xy] >= 1)	// sky
		return;
	const float3 p			= get_position(id.xy, size);
	const float3 flat		= get_normal(p, id.xy, size);
	const float3 look		= normalize(p - eye);
	const float3 normal		= normalize(surface_in[id.xy].xyz);
	float hemi;
	stuff s					= get_stuff(id.xy, hemi);
	// the rain falls where the sky shines
	s.rough					= lerp(s.rough, min(s.rough, 0.5), wetness * saturate(hemi * 2));
	seed					= uint3(id.xy, frame);

	// most of the bright ones may stand behind the walls: a lamp that was really seen from here, or from beside it,
	// gets every second ray
	int2 before;
	const bool is_known	= was_seen(id.xy, p, size, before);
	const uint rays	= is_known && uint(lamp_history[before].a) % 16 >= RAYS_NEW ? 1 : RAYS_NEW;
	const uint last	= is_known ? uint(lamp_history[clamp(before + int2(round((get_random() - 0.5) * 6)), 0,
		int2(size) - 1)].a) / 16 : 0;
	float known		= 0;	// its weight
	float4 random	= float4(get_random(), get_random());	// for each ray the lamp is chosen anew
	uint4 chosen	= 0;
	float4 all		= 0;	// the light, and what of it shines
	float sum		= 0;
	for (uint i = 0; i < lamp_count; ++i)
	{
		const float3 path	= get_nearest(lamps[i], p) - p;
		const float squared	= dot(path, path);
		if (squared >= lamps[i].range * lamps[i].range || dot(path, flat) <= 0)
			continue;
		const float4 light	= get_lamp_light(lamps[i], p, path, squared, normal, look, s);
		if (!any(light > 0))
			continue;
		const float weight	= get_weight(light, s);
		all	+= light;
		sum	+= weight;
		if (i + 1 == last)
			known	= weight;
		const float share	= weight / sum;
		const bool4 taken	= random < share;
		chosen	= select(taken, i, chosen);
		random	= select(taken, random / share, (random - share) / max(1 - share, 0.00001));
	}
	lamp_sum_out[id.xy]	= all;
	if (sum <= 0)
		return;

	const float3 origin	= get_origin(p, flat);
	float3 share	= 0;
	uint seen		= known > 0 ? last : 0;
	for (uint k = 0; k < rays; ++k)
	{
		const uint number	= known > 0 && get_random().x < 0.5 ? last : chosen[k] + 1;
		const lamp l		= lamps[number - 1];
		const float3 around	= get_way(normalize(p - l.position));		// on the side of the lamp that looks here
		const float3 to		= l.position + l.arm * (get_random().x * 2 - 1) +
			around * (l.pattern == NO_PATTERN ? l.right.x : source_size) - p;
		const float far		= length(to);
		const uint casters	= get_casters(id.xy) & (length(l.position - eye) < AT_HAND ? ~PLAYER : ~0);
		if (far > get_housing(l) && is_hidden(origin, to / far, far - get_housing(l), casters))
			continue;
		const float3 path	= get_nearest(l, p) - p;
		const float4 light	= get_lamp_light(l, p, path, dot(path, path), normal, look, s);
		const float weight	= get_weight(light, s);
		const float chance	= known > 0 ? 0.5 * weight / sum + (number == last ? 0.5 : 0) : weight / sum;
		share	+= min(light.rgb / max(all.rgb, 0.00001) / chance, 8) * get_clear(p, normalize(path), length(path));
		if (number < 128 && get_random().x * (weight + known) < weight)	// more would not fit into the history
			seen	= number;
	}
	lamp_share_out[id.xy]	= float4(share / rays, seen);
}
