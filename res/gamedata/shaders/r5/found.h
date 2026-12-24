// What a ray finds, and the light there: for the reflected light and for the mirrors.
#include "r5\bounce.h"

static const float	FAR	= 300;

static uint3 seed;
float2 get_random()		// pcg3d
{
	seed	= seed * 1664525u + 1013904223u;
	seed.x	+= seed.y * seed.z;
	seed.y	+= seed.z * seed.x;
	seed.z	+= seed.x * seed.y;
	seed	^= seed >> 16;
	seed.x	+= seed.y * seed.z;
	seed.y	+= seed.z * seed.x;
	seed.z	+= seed.x * seed.y;
	return (seed.xy >> 8) / 16777216.0;
}

// To a side of the surface, the more often the straighter: then every ray counts the same.
float3 get_way(float3 normal)
{
	const float2 random	= get_random();
	const float z		= random.x * 2 - 1;
	float2 around;
	sincos(random.y * 6.2831853, around.y, around.x);
	return normalize(normal * 1.001 + float3(around * sqrt(max(1 - z * z, 0)), z));
}

float3 get_sky_colour(uint index, uint quarters, float3 way)
{
	for (uint i = 0; i < quarters; ++i)
		way.xz	= float2(-way.z, way.x);
	// the box of the sky is two high and stands on the horizon: dxEnvironmentRender.cpp
	const float far		= max(abs(way.x), abs(way.z));
	float3 place		= way.y <= 2 * far ? float3(way.x, way.y - far, way.z) : float3(way.x * 2, way.y, way.z * 2);
	if (way.y < 0)	// under it the lowest row goes down one more, there lies the bottom
		place	= float3(way.x, way.y * 0.01, way.z) - float3(0, max(far, -way.y), 0);
	return skies[NonUniformResourceIndex(index)].SampleLevel(linear_wrap, place, 0).rgb;
}

float3 get_sky(float3 way)
{
	if (way.y <= 0)
		return get_bright(ground + ambient);
	const float3 color	= sky_color * lerp(get_sky_colour(sky.x, sky.z, way), get_sky_colour(sky.y, sky.w, way),
		sky_weight);
	// as hmodel.h does; and what the weather gives to everything comes from there, not from the walls
	return get_bright(color * color * 1.4 + ambient);
}

float3 get_turned(float3 way, float angle)
{
	float2 turn;
	sincos(angle, turn.y, turn.x);
	return float3(way.x * turn.x - way.z * turn.y, way.y, way.x * turn.y + way.z * turn.x);
}

float3 get_drawn_sky(float3 way)
{
	const float3 turned	= get_turned(way, sky_turn);
	const float3 color	= sky_view * lerp(get_sky_colour(sky_large.x, sky.z, turned),
		get_sky_colour(sky_large.y, sky.w, turned), sky_weight);
	return color;
}

// What the air scatters around the sun. It goes on below the horizon, over the land in the haze. At night there is
// none: the moon has a picture.
float3 get_glow(float3 way, float open)
{
	const float bright	= max(sun_color.r, max(sun_color.g, sun_color.b));
	const float along	= saturate(dot(normalize(float3(way.x, max(way.y, 0), way.z)), to_sun));
	return sun_color / max(bright, 0.001) * saturate(bright * 2 - 0.4) *
		(pow(along, 1500) * 0.7 + pow(along, 90) * 0.16) * lerp(0.4, 1, open);
}

// What is far away turns into this. The weather says how bright, and the colour comes from the sky over the horizon
// there: against the sun the haze burns, on the other side it is cold.
float3 get_fog(float3 way)
{
	const float3 over	= float3(way.x, max(way.y, 0) + 0.2 * max(abs(way.x), abs(way.z)), way.z);
	const float3 seen	= lerp(get_sky_colour(sky.x, sky.z, over), get_sky_colour(sky.y, sky.w, over), sky_weight);
	const float3 tint	= seen * seen / max(dot(horizon, 0.3333), 0.001);
	return lerp(fog, dot(fog, 0.3333) * min(tint, 3), 0.8) + get_glow(way, 0);
}

// A thick fog of the weather lies before the sky as well: over the head one looks through it, along the ground there is
// nothing else.
float3 get_veiled(float3 color, float3 way)
{
	const float thick	= max(250 / fog_far - 1, 0) * 0.25 / max(way.y, 0.04);
	return thick > 0 ? lerp(get_fog(way), color, exp(-thick)) : color;
}

// The sky as it stands behind the level: sky2.ps, in it the sun, and the clouds over it: clouds.vs, clouds.ps.
float3 get_background(float3 way)
{
	float3 color		= get_drawn_sky(way);
	const float open	= smoothstep(0.15, 0.45, dot(color, 0.3333));	// a painted cloud hides the sun
	const float3 glow	= get_glow(way, open);
	color	+= glow;
	if (way.y <= 0)
		return get_veiled(color, way);
	if (any(glow > 0))
		color	+= sun_color / max(sun_color.r, max(sun_color.g, sun_color.b)) *
			smoothstep(cos(0.021), cos(0.018), dot(way, to_sun)) * open * 3;

	// they lie on a flat dome that the wind drives them over in two layers
	const float3 dome	= normalize(get_turned(way, clouds_turn) * float3(0.1, 2.5, 0.1));
	const float4 cover	= colors[NonUniformResourceIndex(clouds.x)].SampleLevel(linear_wrap,
		dome.xz * 0.7 + float2(-0.7071, 0.7071) * time * 0.01, 0)
		+ colors[NonUniformResourceIndex(clouds.y)].SampleLevel(linear_wrap,
			dome.xz * 2.8 + float2(-0.9239, 0.3827) * time * 0.005, 0);
	return get_veiled(lerp(color, clouds_color.rgb * cover.rgb, saturate(clouds_color.a * pow(dome.y, 25) * cover.a)),
		way);
}

// What of it is seen in a mirror: below the horizon there is always something, though it may be too far for the rays.
float3 get_view(float3 way)
{
	return way.y <= 0 ? get_fog(way) : get_background(way);
}

struct place
{
	float3	position;
	float3	normal;
	float3	albedo;
	float	shine;		// by itself, as brightness
};

// False if the ray leaves the level. The colour is as blurred as the level of its texture says.
bool find(float3 origin, float3 way, float level, out place found)
{
	RayQuery<RAY_FLAG_NONE> query;
	query.TraceRayInline(scene, RAY_FLAG_NONE, REST | SHINING, get_ray(origin, way, FAR));
	while (query.Proceed())
		if (!is_hole(query.CandidateInstanceID() + query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
			query.CandidateTriangleBarycentrics(), query.CandidateTriangleRayT()))
			query.CommitNonOpaqueTriangleHit();

	found.position	= origin + way * query.CommittedRayT();
	found.normal	= -way;
	found.albedo	= 0;
	found.shine		= 0;
	if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
		return false;
	float3 normal	= 0;
	if (query.CommittedInstanceID() >= MODEL)
	{
		const uint index	= query.CommittedInstanceID() - MODEL + query.CommittedGeometryIndex();
		model_surface m		= { 0, NO_FACES, NOT_BENT, 0 };		// grey, if there are too many of them
		if (index < MAX_MODELS)
			m	= models[index];
		found.shine		= m.shine * m.shine;
		if (m.first_face == NO_FACES)	// its smallest level is all of it on the average
			found.albedo	= colors[NonUniformResourceIndex(m.color)].SampleLevel(linear_wrap, 0.5, 16).rgb;
		else
		{
			const face f	= faces[m.first_face + query.CommittedPrimitiveIndex()];
			found.albedo	= colors[NonUniformResourceIndex(m.color)].SampleLevel(linear_wrap,
				get_uv(f, query.CommittedTriangleBarycentrics()), level).rgb;
			if (m.first_vertex == NOT_BENT)
				normal	= mul((float3x3)query.CommittedObjectToWorld3x4(), get_normal(f.normal));
			else
			{
				const float3 corner	= bent[m.first_vertex + (f.corners.x & 0xffff)];
				normal	= cross(bent[m.first_vertex + (f.corners.x >> 16)] - corner,
					bent[m.first_vertex + (f.corners.y & 0xffff)] - corner);
			}
		}
	}
	else
	{
		const surface s		= surfaces[query.CommittedInstanceID() + query.CommittedGeometryIndex()];
		normal				= mul((float3x3)query.CommittedObjectToWorld3x4(),
			get_normal(normals[s.first_normal + query.CommittedPrimitiveIndex()]));
		found.albedo		= colors[NonUniformResourceIndex(s.color)].SampleLevel(linear_wrap,
			get_uv(s, query.CommittedPrimitiveIndex(), query.CommittedTriangleBarycentrics()), level).rgb;
	}
	if (any(normal))
		found.normal	= normalize(dot(normal, way) > 0 ? -normal : normal);
	found.position	+= found.normal * 0.01;
	return true;
}

// How much of the light goes on in this direction, 1 would be the same to all sides: haze throws most of it forward.
float get_phase(float cosine)
{
	const float g	= 0.65;
	return lerp(1, (1 - g * g) / pow(max(1 + g * g - 2 * g * cosine, 0.01), 1.5), 0.55);
}

// What the lamps bring to a place, as brightness: to a surface, or without a normal to smoke, that does not care from
// which side it comes. One of them is asked whether something stands before it, the brighter it is here, the more
// often, and stands for all.
float3 get_lamps(float3 position, float3 normal)
{
	const bool is_smoke	= !any(normal);
	float3 chosen	= 0;
	float random	= get_random().x;
	float3 to		= 0;
	float sum		= 0;
	float housing	= 0;
	for (uint i = 0; i < lamp_count; ++i)
	{
		const float3 path	= get_nearest(lamps[i], position) - position;
		const float squared	= dot(path, path);
		if (squared >= lamps[i].range * lamps[i].range)
			continue;
		const float3 side	= path / sqrt(max(squared, 0.0001));
		const float3 beam	= get_beam(lamps[i], side, squared);
		const float3 light	= get_bright(beam * (is_smoke ? 1 : saturate(dot(normal, side))));
		const float weight	= dot(light, 0.3333);
		sum	+= weight;
		if (weight <= 0)
			continue;
		const float share	= weight / sum;
		if (random < share)
		{
			chosen	= light / weight;
			to		= path;
			housing	= get_housing(lamps[i]);
			random	/= share;
		}
		else
			random	= (random - share) / (1 - share);
	}
	const float distance	= length(to);
	return sum > 0 && (distance <= housing || !is_hidden(position, to / distance, distance - housing)) ?
		chosen * sum * get_clear(position, to / max(distance, 0.001), distance) : 0;
}

// What the sun and the lamps bring there.
float3 get_light(place at)
{
	float3 light	= get_lamps(at.position, at.normal);
	const float sun	= dot(at.normal, to_sun);
	if (sun > 0 && any(sun_color > 0) && !is_hidden(at.position, to_sun, 1000))
		light	+= get_bright(sun_color * sun) * get_sunshine(at.position);
	return light;
}

// All the light around that place, if the last frame saw it: so the light goes on from surface to surface.
bool recall(float3 position, out float3 light)
{
	light	= 0;
	const float4 screen	= mul(m_previous, float4(position, 1));
	const float2 place	= screen.xy / screen.w * float2(0.5, -0.5) + 0.5;
	if (is_fresh || screen.w <= 0 || any(place < 0) || any(place >= 1))
		return false;
	const int2 pixel	= int2(place * extent);
	const float expected	= length(position - eye_previous);
	const float4 before	= history[pixel];
	light	= before.rgb;
	return before.a > 3 && abs(history_distance[pixel] - expected) < 0.05 + expected * 0.02;
}

// How much of the light a surface throws back: the textures of the game are darker than the things in them.
float3 get_share(place at)
{
	return min(get_bright(at.albedo) * lumscale, 0.9);
}

// The light that comes there from around: known from the last frame, or one more ray brings it, from the sky or from
// the next surface.
float3 get_around(place at, float level)
{
	float3 around;
	if (recall(at.position, around))
		return around;
	const float3 way	= get_way(at.normal);
	place next;
	return find(at.position, way, level, next) ? get_light(next) * get_share(next) : get_sky(way);
}
