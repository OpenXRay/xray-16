// DX12: what is seen in a surface that shines. One ray from every such pixel to where the eye looks after the
// reflection. The share in alpha: up to 1 of a surface that shines or of water; from 1 to 2 of a puddle, 2 is all
// puddle; from 2 to 3 how wet a surface is that the rain falls on; 4 of glass, what lies behind it has nothing of that.
#include "r5\found.h"
#include "r5\tone.h"

// how rough: above the surface is dull and mirrors only the light from around, as bounce_spread.cs has it
static const float	SHINES_FROM	= 0.5;
static const float	SHINES_ALL	= 0.35;		// below all that is seen in it comes from the rays
static const float	BRIGHTEST	= 6;
// in layer: r5_mirror_rays. Without the rays the water shows the sky, and nothing else shines
static const uint	TRACED		= 1;

// If a roof keeps the rain off this place. Leaves do not, nor does who stands there; and as it never falls quite
// straight, the edge is not a line.
bool is_sheltered(float3 place)
{
	// every drop comes at an angle of its own: around what stays dry the ground is spotted
	const float2 slant	= float2(get_hills(place.xz * 35 + place.y * 35),
		get_hills(place.zx * 35 + place.y * 35 + 17)) - 0.5;
	RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_NON_OPAQUE> query;
	query.TraceRayInline(scene, RAY_FLAG_NONE, LEVEL,
		get_ray(place, normalize(float3(slant.x * 0.45, 1, slant.y * 0.45)), 60));
	query.Proceed();
	return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}

// How much of a puddle stands there: 1 is all water. The map tells how high it lies around, and the ground itself where
// the shore is.
float get_puddle(shining s)
{
	static const float	SHORE	= 0.02;		// metres of water, less of it lets the ground through
	const float2 at		= (s.position.xz - flood_corner) / FLOOD_STEP - 0.5;
	const int2 first	= int2(floor(at));
	if (wetness <= 0 || s.rough < 0 || s.flat.y < 0.9 || any(first < 1) || any(first > FLOOD_SIZE - 3))
		return 0;
	float level = 0, weight = 0, covered = 0;
	for (int i = 0; i < 4; ++i)
	{
		const int2 corner	= int2(i % 2, i / 2);
		const float flood	= flood_in[first + corner];
		const float2 part	= 1 - abs(at - first - corner);
		const float share	= part.x * part.y + 0.0001;
		if (flood <= ground_in[first + corner] + 0.002)
		{
			// nothing is known of the water where it is dry, or where a roof is above
			covered	+= ground_in[first + corner] > s.position.y + 0.3 ? share : 0;
			continue;
		}
		level	+= flood * share;
		weight	+= share;
	}
	if (weight <= 0)
		return 0;
	const float depth	= level / weight - (1 - wetness) * FLOOD_DEPTH - s.position.y - get_grain(s.position.xz);
	const float2 edge	= min(at, FLOOD_SIZE - 1 - at) * FLOOD_STEP;
	// or the places of the map would show under the edge of a roof
	const float open	= smoothstep(0.6, 0.4, covered + (get_hills(s.position.xz * 9) - 0.5) * 0.4);
	// far below a roof that the rain falls on
	return depth > FLOOD_DEPTH * 2 ? 0 : smoothstep(0, SHORE, depth) * open * saturate(min(edge.x, edge.y) / 4);
}

// How wet a surface is that no puddle stands on: walls less than what lies open to the sky.
float get_wet(shining s)
{
	if (wetness <= 0 || s.rough < 0 || s.is_water || s.is_glass)
		return 0;
	if (is_sheltered(get_origin(s.position, s.flat) + s.flat * 0.03))
		return 0;
	return wetness * lerp(0.6, 1, saturate(s.flat.y)) * (0.5 + 0.5 * get_hills(s.position.xz * 2 + s.position.y));
}

// Rings from the drops: in every cell one after another, each at a new place.
float2 get_rings(float2 place)
{
	float2 slope = 0;
	for (int i = 0; i < 2; ++i)
	{
		const float2 net	= place * (3.1 + i * 1.7) + i * 17;
		const float2 cell	= floor(net);
		const float moment	= time * 1.3 + get_hash(cell) * 10;
		const float2 middle	= 0.3 + 0.4 * float2(get_hash(cell + floor(moment) * 7.3),
			get_hash(cell + floor(moment) * 3.7 + 5));
		const float2 away	= net - cell - middle;
		const float far		= length(away);
		const float ring	= frac(moment) * 0.5;
		const float wave	= sin((far - ring) * 40) * exp(-pow((far - ring) * 14, 2)) * (1 - frac(moment));
		slope	+= away / max(far, 0.01) * wave;
	}
	return slope * rain;
}

// The lamps and the fires that the ray passes on its way: they shine, but the scene does not hold them all.
float3 get_flames(float3 origin, float3 way, float reach)
{
	float3 light = 0;
	for (uint i = 0; i < lamp_count; ++i)
	{
		const lamp l		= lamps[i];
		const float3 path	= l.position - origin;
		const float along	= dot(path, way);
		if (along <= 0 || along >= reach || dot(-normalize(path), l.axis) < l.cone ||
			(l.pattern == NO_PATTERN && l.right.z > 0.5))
			continue;
		const float radius	= max(l.pattern == NO_PATTERN ? l.right.x : 0, 0.12);
		float3 away			= (path - way * along) / radius;
		if (radius > 0.12)	// flames stand higher than they are wide
			away.y	*= 0.5;
		const float3 tint	= l.color / max(max(l.color.r, l.color.g), max(l.color.b, 0.001));
		light	+= tint * smoothstep(1, 0.2, length(away)) * clamp(0.5 / radius, 1, BRIGHTEST);
	}
	return light;
}

// The bolt of a lightning, from its middle in the clouds down to the ground, and the glow around it: neither the scene
// nor the picture of the sky holds it. The sun of that moment is its light.
float3 get_lightning(float3 way)
{
	const float2 side	= normalize(way.xz + 0.00001);
	const float2 there	= normalize(to_lightning.xz + 0.00001);
	if (!is_lightning || way.y <= 0 || dot(side, there) <= 0)
		return 0;
	const float aside	= side.x * there.y - side.y * there.x;
	const float bent	= (get_hills(float2(way.y * 20, there.x * 90)) - 0.5) * 0.09 +
		(get_hills(float2(way.y * 90, there.y * 90)) - 0.5) * 0.025;
	const float bolt	= way.y < to_lightning.y ? exp(-pow((aside - bent) * 220, 2)) * 5 : 0;
	return sun_color * (bolt + pow(saturate(dot(way, to_lightning)), 40) * 0.5);
}

// The sky comes into the picture as it is, but what is seen in a mirror is still pressed under white there, by
// get_pressed: this takes it back beforehand, or the sky would be darker and greyer in the water than above it.
float3 get_mirrored_view(float3 way)
{
	const float eyes	= max(exposure[uint2(0, 0)], 0.001);
	const float3 wanted	= min((get_view(way) + get_lightning(way)) * eyes, 1.5);
	return get_unpressed(wanted) / eyes;
}

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	const float2 size	= get_size();
	if (any(id.xy >= uint2(size)))
		return;
	mirror_out[id.xy]	= 0;
	shining s			= get_shining(id.xy, size);
	if (s.rough < 0)	// sky
		return;
	seed				= uint3(id.xy, frame);

	float share			= saturate((SHINES_FROM - s.rough) / (SHINES_FROM - SHINES_ALL));
	if (s.is_polished)	// the glaze is nearly even, deferred.ps has left few bumps on it
		s.normal	= normalize(lerp(s.flat, s.normal, 0.15));
	const float puddle	= s.is_water || s.is_glass ? 0 : get_puddle(s);
	if (puddle > 0)
	{
		// the wind drives small ripples over it, in still air it is a mirror. The smallest of all draw a lamp out into
		// a streak. It is shallow water: all of them are low, one always sees what stands on the other side
		const float2 driven	= s.position.xz * 7 - wind.xy * time * 5;
		const float2 slope	= get_rings(s.position.xz) * 0.12 +
			(float2(get_hills(driven), get_hills(driven.yx + 17)) - 0.5) * (0.004 + 0.035 * wind.z) +
			(get_random() - 0.5) * (0.004 + 0.008 * rain);
		s.normal	= normalize(float3(slope.x, 1, slope.y));
		s.flat		= float3(0, 1, 0);
		s.rough		= 0;
		share		= 1 + puddle;
	}
	const float wet		= puddle > 0 ? 0 : get_wet(s);
	float hemi;
	const float film	= get_film(get_stuff(id.xy, hemi).kind, albedo[id.xy].a, wet);
	if (wet > 0)
	{
		// a film of water lies over the grain
		s.normal	= normalize(lerp(s.flat, s.normal, 0.5));
		s.rough		= min(s.rough, 0.22);
		share		= 2 + wet;
	}
	if (s.is_glass)
	{
		// old panes are never quite even
		s.normal	= normalize(s.flat + (float3(get_hills(s.position.xy * 3 + s.position.z),
			get_hills(s.position.yz * 3), get_hills(s.position.zx * 3)) - 0.5) * 0.02);
		share		= 4;
	}
	if (share <= 0 || !((layer & TRACED) || s.is_water))
		return;

	const float3 look	= normalize(s.position - eye);
	const float reflects	= get_reflected(dot(-look, s.normal));
	if (wet > 0 && reflects * reflects * film < 0.05)
	{
		// from the front a wet wall shows hardly anything: the light from around it is enough, and spares a ray
		mirror_out[id.xy]	= float4(sqrt(bounce_in[id.xy].rgb), share);
		return;
	}
	if (wet > 0 && s.flat.y > 0.7)
	{
		// the drops draw rings into the film as well, smaller ones than into a puddle, and steeper: the rays spread
		// here, lower ones would be lost. Far away they are finer than a pixel
		const float2 slope	= get_rings(s.position.xz * 2) * 0.25 * saturate(2 - length(s.position - eye) / 8);
		s.normal	= normalize(s.normal + float3(slope.x, 0, slope.y));
	}
	// the duller the surface, the wider the rays spread
	const float spread	= s.rough * s.rough;
	float3 way			= normalize(reflect(look, s.normal) + (get_way(s.normal) - s.normal) * spread);
	const float inside	= dot(way, s.flat);
	if (inside < 0.02)	// a bump must not send the ray into the surface
		way				= normalize(way + s.flat * (0.02 - inside));

	float3 light;
	place first;
	const float3 origin	= get_origin(s.position, s.flat);
	float distance		= FAR;
	if ((layer & TRACED) && find(origin, way, 0, first))
	{
		distance	= length(first.position - s.position);
		light	= sqrt(get_light(first) + get_around(first, 4) + first.shine) * first.albedo;
		// as combine_1.ps: into the fog, and with it into the sky
		const float far	= saturate((distance - fog_near) / (fog_far - fog_near));
		light	= lerp(lerp(light, get_fog(way), far), get_mirrored_view(way), far * far);
	}
	else
		light	= get_mirrored_view(way);
	// on what is only smooth they shine already, from lamp_rays
	if ((layer & TRACED) && (share > 1 || s.is_water || s.is_polished))
		light	+= get_flames(origin, way, distance);
	mirror_out[id.xy]	= float4(min(light, BRIGHTEST), share);
}
