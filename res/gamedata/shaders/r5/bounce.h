// What the passes of the reflected light share. They work on every second pixel both ways, only the last one brings it
// to all.
#include "r5\rays.h"
#include "r5\air.h"
#include "r5\surface.h"

struct lamp	// CRayTracer::SLamp
{
	float3	position;
	float	range;		// here its light ends
	float3	color;
	float	cone;	// cosine of the angle around the axis, -1 for all sides
	float3	axis;
	float	core;		// and this is as far as the game wants it to shine
	// without a pattern it holds the radius of the lamp in x, in y how much it shines along the axis and not to all
	// sides, and in z 1 if the scene has its body, a half if it has one that no ray finds
	float3	right;
	uint	pattern;	// of its beam, among colors; NO_PATTERN if it is even
	float3	arm;		// from its middle to its end: a tube shines with all its length. 0 if it is round
	float	unused;
};
struct puff	// CRayTracer::SPuff
{
	float3	position;
	float	radius;		// it is soft: the thickest in the middle, and there nearly nothing is left of it
	float	thickness;	// through the middle: exp(-thickness) of the light comes out on the other side
	float3	unused;
};
struct model_surface	// CRayTracer::SModelSurface
{
	uint	color;			// among colors
	uint	first_face;		// among faces
	uint	first_vertex;	// among bent, NOT_BENT if it never bends
	float	shine;			// by itself
};
static const uint	NO_FACES	= 0xffffffff;	// there was no room for them
static const uint	NOT_BENT	= 0xffffffff;
static const uint	MAX_LAMPS	= 128;
static const uint	MAX_PUFFS	= 64;
static const uint	NO_PATTERN	= 0xffffffff;
static const uint	MAX_MODELS	= 512;

cbuffer bounce : register(b1)	// CRayTracer::SBounce
{
	float4x4	m_previous;		// from the world to the screen of the last frame
	float3		eye_previous;
	uint		frame;
	float3		to_sun;
	uint		lamp_count;
	float3		sun_color;
	float		sky_weight;		// how much of the second sky there is
	float3		sky_color;
	uint		is_fresh;		// there is no last frame
	float3		ground;			// what a ray sees that misses all and goes down
	float		lumscale;		// of what a surface throws back: get_share
	uint4		sky;			// which two of skies, and how many quarters each is turned
	float3		fog;			// what is far away turns into
	float		fog_near;
	float3		ambient;		// that is everywhere
	float		fog_far;
	float3		sky_view;		// the brightness of the sky as the eye sees it
	float		wetness;		// of the ground: 0 is dry, 1 after a long rain
	uint2		sky_large;		// the same two of skies in full size
	float		time;
	float		rain;			// falls now
	float4		wind;			// where it blows to along x and z, how hard from 0 to 1
	float		haze;			// share of the light that the air catches on every metre
	float		gloss_factor;	// r2_gloss_factor
	uint		puff_count;
	float		sky_turn;		// what is left of the rotation of the sky beside its quarters
	float4		clouds_color;	// how much there is of them in w
	uint2		clouds;			// which two of colors
	float		clouds_turn;
	float		cloud_shade;	// how much of the sun a cloud takes away
	float2		clouds_way;		// how far the wind has taken them, along x and z
	float		cloud_cover;	// share of the sky that they hide
	uint		has_motion;
	float3		horizon;		// what the sky looks like there, on the average of all sides
	float		is_lightning;	// 1 while it burns
	float3		to_lightning;
	float		unused2;
	float2		flood_corner;	// of the map of the water, along x and z
	float2		unused3;
	lamp		lamps[MAX_LAMPS];
	model_surface	models[MAX_MODELS];	// the InstanceID after MODEL and the index of the geometry together say which
	puff		puffs[MAX_PUFFS];
};

// light that comes to a surface, as brightness; how many frames it was gathered
Texture2D<float4>		bounce_a			: register(t7);
Texture2D<float4>		bounce_b			: register(t8);
Texture2D<float4>		history				: register(t9);		// the same of the last frame
Texture2D<float>		history_distance	: register(t10);	// from the eye
// of every pixel: its normal with the bumps, and how rough it is, 2 more if it is polished
Texture2D<float4>		surface_in			: register(t11);
Texture2D<float4>		mirror				: register(t12);	// what is seen in it; how much of a mirror it is
Texture2D<float4>		mirror_history		: register(t13);	// the same of the last frame; distance from the eye
// its normal with the waves; distance from the eye, 0 if there is no water
Texture2D<float4>		water				: register(t14);
// the light in it, one pixel for AIR by AIR of the frame; how far the eye looks through it
Texture2D<float4>		air					: register(t15);
Texture2D<float4>		air_history			: register(t16);	// the same of the last frames
Texture2D<float4>		bounce_in			: register(t17);	// bounce_out when it is finished
// mirror_finished_out; alpha tells how much of it to take: mirror_rays.cs
Texture2D<float4>		mirror_in			: register(t18);
Texture2D<float4>		albedo				: register(t19);	// of every pixel, and its gloss
Texture2D<float4>		position_in			: register(t20);	// in w the baked light of the sky and the material
Texture2D<float4>		light_in			: register(t21);	// what shines by itself
Texture2D<float>		exposure			: register(t22);	// of the eye, CPostProcess
// the brightness of all lamps as if nothing stood in the way; in w what of it shines
Texture2D<float4>		lamp_sum			: register(t23);
// how much of it is there; the lamp that was seen last from here, the first one is 1
Texture2D<float4>		lamp_share			: register(t24);
// the same of the last frames; how many they were, up to 15, and 16 times the lamp
Texture2D<float4>		lamp_history		: register(t25);
Texture2D<float4>		lamp_history_now	: register(t26);
Texture2D<float>		distance_previous	: register(t27);	// from the eye, in the last frame: CPostProcess
Texture2D<float>		sun_shadow			: register(t28);	// shadow_out when it is finished
Texture2D<float4>		smoke_history		: register(t29);	// smoke_history_out of the last frame
// from where the light of bounce_a comes: the ways to it, each as much as it is bright; in w how bright it is
Texture2D<float4>		way_a				: register(t30);
Texture2D<float4>		way_b				: register(t31);
Texture2D<float4>		way_history			: register(t32);
Texture2D<float>		ground_in			: register(t33);	// flood.cs: how high the land lies around the eye,
Texture2D<float>		flood_in			: register(t34);	// and the water after a long rain
Texture2D<float4>		motion				: register(t35);	// deferred.ps
RWTexture2D<float4>		bounce_a_out		: register(u4);
RWTexture2D<float4>		bounce_b_out		: register(u5);
RWTexture2D<float4>		history_out			: register(u6);
RWTexture2D<float>		history_distance_out	: register(u7);
RWTexture2D<float4>		bounce_out			: register(u8);		// of the whole frame
RWTexture2D<float4>		mirror_out			: register(u9);
RWTexture2D<float4>		mirror_history_out	: register(u10);
RWTexture2D<float4>		mirror_finished_out	: register(u11);
RWTexture2D<float4>		air_out				: register(u12);
RWTexture2D<float4>		air_history_out		: register(u13);
RWTexture2D<float4>		frame_out			: register(u14);	// the picture, the sky is in it already
RWTexture2D<float4>		surface_out			: register(u15);	// surfaces.cs
RWTexture2D<float4>		lamp_sum_out		: register(u16);
RWTexture2D<float4>		lamp_share_out		: register(u17);
RWTexture2D<float4>		lamp_history_out	: register(u18);
// the light in the air, smoke.h, as brightness; how many frames it was gathered
RWTexture2D<float4>		smoke_history_out	: register(u19);
RWTexture2D<float4>		smoke_out			: register(u20);	// the same as CForward takes it for the smoke
RWTexture2D<float4>		way_a_out			: register(u21);
RWTexture2D<float4>		way_b_out			: register(u22);
RWTexture2D<float4>		way_history_out		: register(u23);
RWTexture2D<float>		ground_out			: register(u24);
RWTexture2D<float>		flood_out			: register(u25);

static const int		FLOOD_SIZE	= 512;		// CRayTracer::FLOOD_SIZE
static const float		FLOOD_STEP	= 0.15;		// metres
static const float		FLOOD_DEPTH	= 0.22;		// as much as falls
TextureCube<float4>		skies[]				: register(t0, space2);
Texture2D<float4>		colors[]			: register(t0, space3);

// The numbers of the game are those of the picture, and the eye sees about their square as brightness. Light is added
// up, and goes from wall to wall, as brightness: added up as it stands in the picture it would leave a room with a
// window black by day.
float4 get_bright(float4 picture)
{
	return picture * picture;
}

float3 get_bright(float3 picture)
{
	return picture * picture;
}

// How much light gets through the smoke on this way.
float get_clear(float3 from, float3 way, float length)
{
	float thickness = 0;
	for (uint i = 0; i < puff_count; ++i)
	{
		const float3 path	= puffs[i].position - from;
		const float along	= dot(path, way);
		const float squared	= (dot(path, path) - along * along) / (puffs[i].radius * puffs[i].radius);
		if (squared > 2.5)
			continue;
		// the way may begin or end in it
		const float2 ends	= saturate((float2(length, 0) - along) / (2 * puffs[i].radius) + 0.5);
		thickness	+= puffs[i].thickness * exp(-2 * squared) * (ends.x - ends.y);
	}
	return exp(-thickness);
}

// What is too small for the triangles of the ground: where it is all even, the water gathers here.
float get_grain(float2 place)
{
	// each one turned against the other, or the shores would follow a net; what is small is shallow, or they would be
	// ragged
	const float2 turned	= float2(place.x * 0.8 - place.y * 0.6, place.x * 0.6 + place.y * 0.8);
	return (get_hills(place * 0.35) - 0.5) * 0.1 + (get_hills(turned * 0.9 + 31) - 0.5) * 0.045 +
		(get_hills(place.yx * 2.7 + 7) - 0.5) * 0.012;
}

// How much of the sun comes to this place through the smoke and between the clouds. Their shadows go over the land with
// the wind.
float get_sunshine(float3 p)
{
	static const float HEIGHT	= 250;
	float hidden = 0;
	if (cloud_shade > 0)
	{
		const float2 place	= p.xz + to_sun.xz / max(to_sun.y, 0.2) * (HEIGHT - p.y) - clouds_way;
		const float thick	= get_hills(place / 75) * 0.6 + get_hills(place.yx / 31 + 17) * 0.28 +
			get_hills(place / 13 + 5) * 0.12;
		const float edge	= lerp(0.8, 0.2, cloud_cover);
		hidden	= smoothstep(edge - 0.05, edge + 0.05, thick) * cloud_shade;
	}
	return get_clear(p, to_sun, 1000) * (1 - hidden);
}

// Like a real lamp: very bright beside it, and with twice the distance a quarter of that is left. These numbers are
// those of the picture, so here it is a half. Midway to the end of its core it is as bright as the game wants it. An
// eye beside it narrows: a flash or a lamp before a wall shall not wash it out.
float get_falloff(lamp l, float squared)
{
	const float window	= saturate(1 - pow(squared / (l.range * l.range), 2));
	static const float MUCH	= 1.2;
	const float near	= 0.465 * l.core / sqrt(squared + 0.01);
	return near * (1 + 1 / MUCH) / (1 + near / MUCH) * window * window;
}

// The place on it that is the nearest to that one.
float3 get_nearest(lamp l, float3 p)
{
	return l.position + l.arm * clamp(dot(p - l.position, l.arm) / max(dot(l.arm, l.arm), 0.000001), -1, 1);
}

// What is nearer to it than this is the lamp itself and casts no shadow, as with its shadow map: SMAP_near_plane. The
// case lies around the panes.
float get_housing(lamp l)
{
	return 0.1 + (l.pattern == NO_PATTERN && l.right.z > 0 ? l.right.x * 2 : 0);
}

// What of a lamp goes to a place, seen from which it lies on that side, as if it was near.
float3 get_beam(lamp l, float3 side)
{
	const float along	= dot(-side, l.axis);
	if (along < l.cone)
		return 0;
	float3 light	= l.color;
	if (l.pattern == NO_PATTERN)
		light	*= lerp(1, lerp(0.35, 1, smoothstep(-0.2, 0.8, along)), l.right.y);
	else
	{
		// the cone goes round the corners of the square that carries the pattern
		const float wide	= sqrt(max(1 / (l.cone * l.cone) - 1, 0)) / 1.4143;
		const float2 at		= float2(dot(-side, l.right), dot(-side, cross(l.axis, l.right))) / (along * wide);
		if (any(abs(at) > 0.99))
			return 0;
		light	*= colors[NonUniformResourceIndex(l.pattern)].SampleLevel(linear_wrap, at * 0.5 + 0.5, 0).rgb;
	}
	return light;
}

// And what of it comes there.
float3 get_beam(lamp l, float3 side, float squared)
{
	return get_beam(l, side) * get_falloff(l, squared);
}

// What is in this pixel, without the water and the glass before it.
stuff get_stuff(int2 pixel, out float hemi)
{
	uint kind;
	unpack(position_in[pixel].w, hemi, kind);
	stuff s	= get_stuff(kind, albedo[pixel]);
	s.rough	= surface_in[pixel].w % 2;	// without the mark of what is polished
	return s;
}

int2 get_pixel(uint2 id)
{
	return int2(id) * 2;
}

// The light from around changes slowly: in every frame only every second place of the board sends its ray, in the next
// one the others.
bool is_turn(uint2 id)
{
	return ((id.x + id.y + frame) & 1) == 0;
}

// Which of the pixels of the frame looks through the air for all around it: in every frame another one.
static const uint	AIR			= 4;
int2 get_air_pixel(uint2 id, float2 size)
{
	const uint n	= frame * 7 % (AIR * AIR);
	return min(int2(id * AIR + uint2(n % AIR, n / AIR)), int2(size) - 1);
}

float get_air_way(float3 p, float distance)
{
	return distance >= 0.99999 ? AIR_RANGE : min(length(p - eye), AIR_RANGE);
}

// What the last frames have gathered of the light on this way. Most of it hangs somewhere on the way, so it moves on
// the screen as the middle of it does.
bool recall_air(float3 way, float far, out float3 light)
{
	const float4 screen	= mul(m_previous, float4(eye + way * far * 0.5, 1));
	const float2 place	= screen.xy / screen.w * float2(0.5, -0.5) + 0.5;
	const float4 before	= air_history[int2(saturate(place) * (extent - 1))];
	light	= before.rgb;
	return !is_fresh && screen.w > 0 && all(place >= 0) && all(place < 1) && get_air_difference(far, before.a) < 1;
}

// Leaves, twigs, grass: the neighbours lie on other surfaces, a normal means nothing here.
bool is_rough(float3 p, float3 normal, int2 pixel, float2 size)
{
	const float thickness	= 0.03 + pixel_size * length(eye - p) * 2;
	uint off	= 0;
	for (int i = 0; i < 4; ++i)
	{
		const int2 step	= i < 2 ? int2(i * 2 - 1, 0) : int2(0, i * 2 - 5);
		off	+= abs(dot(get_position(pixel + step, size) - p, normal)) > thickness;
	}
	return off > 1;
}

// How much the light at another place says about this one: all if it is on the same surface; around leaves, if it is
// near.
float get_likeness(float3 way, float3 normal, bool rough, float thickness)
{
	return saturate(1 - (rough ? length(way) / (0.8 + thickness * 2) : abs(dot(way, normal)) / thickness));
}

static const float		HUD			= 0.02;		// the weapon in the hands lies before this depth, CRender::rmNear

// InstanceMask of what casts a shadow into this pixel. The hands have a projection of their own, the body would shade
// them as it likes.
uint get_casters(int2 pixel)
{
	return REST | GRASS | (depth[pixel] < HUD ? 0 : PLAYER);
}

// Where the last frame had what is in this pixel: on the screen, from 0 to 1, and how far from the eye. What moves by
// itself has told it, deferred.ps, and around all the rest only the eye has moved. False if that was behind the eye.
bool find_motion(int2 pixel, float3 p, float2 size, out float2 place, out float expected)
{
	const float4 told	= has_motion ? motion[pixel] : 0;
	const float distance	= length(p - eye);
	const bool in_hands	= depth[pixel] < HUD;
	if (told.w > 0 && (in_hands || abs(distance - told.w) < told.w * 0.02 + 0.02))	// else something is drawn over it
	{
		place		= (pixel + 0.5) / size - told.xy;
		// the hands have a projection of their own, p is not where they are
		expected	= in_hands ? distance : told.z;
		return true;
	}
	const float4 screen	= mul(m_previous, float4(p, 1));
	place		= screen.xy / screen.w * float2(0.5, -0.5) + 0.5;
	expected	= length(p - eye_previous);
	return screen.w > 0;
}

// Which pixel of the last frame had it, if it saw it at all: something else may have stood before it.
bool was_seen(int2 now, float3 p, float2 size, out int2 pixel)
{
	float2 place;
	float expected;
	const bool is_found	= find_motion(now, p, size, place, expected);
	pixel	= int2(place * size);
	return !is_fresh && is_found && all(place >= 0) && all(place < 1) &&
		abs(distance_previous[pixel] - expected) < expected * 0.02 + 0.03;
}

// What shines in this pixel: the water, if it is there, or the surface itself.
struct shining
{
	float3	position;
	float3	normal;		// with the bumps or the waves
	float3	flat;		// without
	float	rough;		// 0 is a mirror, below zero nothing is there
	bool	is_water;
	bool	is_glass;		// before what else is seen in this pixel
	bool	is_polished;	// tiles and the like
};

shining get_shining(int2 pixel, float2 size)
{
	shining s;
	const float4 waves	= water[pixel];
	s.is_water		= waves.w > 0;
	s.is_glass		= waves.w < 0;
	s.is_polished	= false;
	if (waves.w != 0)
	{
		s.position	= eye + normalize(get_way_from_eye((pixel + 0.5) / size, 0.5)) * abs(waves.w);
		s.flat		= s.is_water ? float3(0, 1, 0) : waves.xyz;
		s.normal	= waves.xyz;
		s.rough		= 0;
		return s;
	}
	const float4 surface	= surface_in[pixel];
	s.position	= get_position(pixel, size);
	s.flat		= get_normal(s.position, pixel, size);
	s.normal	= normalize(surface.xyz);
	s.rough		= depth[pixel] < 1 ? surface.w % 2 : -1;
	s.is_polished	= surface.w >= 2;
	return s;
}
