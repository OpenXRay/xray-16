// DX12: the light in the air. On the way from the eye to what it sees a few places are taken, and rays ask there for
// the sun and for the lamps: where they shine, the haze glows. So every light has a body of its own, and what stands in
// it cuts it. One pixel for sixteen of the frame, air_gather makes a calm picture of them. It is brightness, as all
// light that is added up.
#include "r5\found.h"

static const uint	SUN_STEPS	= 4;
static const uint	LAMP_STEPS	= 2;
// times as many where nothing is known yet: at the edge of a turning eye they would hang there as spots
static const uint	MORE		= 4;
// the eye is used to the dark where they shine, they would drown all in their fog
static const float	LAMPS		= 0.55;
static const float	OUTSIDE		= 0.3;	// of the lamps, under the open sky
// no more of it comes into the picture, however near a lamp shines into the eye: a few places on the way could not tell
// it calmly
static const float	GLARE		= 0.5;
static const float	SUN_GLARE	= 0.33;	// the same for the sun: the clouds and the trees around it stay to be seen
// metres before the eye where the light of the lamps in the air only comes up: who stands in a beam would see nothing
// else
static const float	CLEAR		= 3;
// how much more of it at most comes from a lamp that shines into the eye than from one that shines aside
static const float	BLINDING	= 2.5;
static const float	ROOM		= 7;	// under a roof there is dust in the air
static const float	OPEN		= 2.5;	// under the open sky: one sees the rays of the sun between the trees

// The haze hangs in clouds, that go with the wind; in a room they only turn slowly.
float get_haze(float3 at, float dust)
{
	const float3 p		= at - float3(wind.x, 0, wind.y) * time * (dust > OPEN ? 0.05 : 0.4 + 2 * wind.z);
	const float clouds	= get_hills(p.xz * 0.21 + p.y * 0.17) * 0.9 +
		get_hills(p.zx * 0.8 + float2(p.y * 0.7, time * 0.06)) * 0.7;
	return haze * dust * (0.2 + clouds);
}

// Before a lamp that shines to one side there is a cone of light in the air, and beside it nothing: so one sees from
// the other end of a corridor where it stands. A round one fills all the room, there it would only be a fog. The
// torches and the fires are as they are.
static const float	CONE		= 0.68;		// cosine of its half
bool is_hanging(lamp l)
{
	return l.pattern == NO_PATTERN && l.right.y > 0.5;
}

// One place on a tube stands for all of it, another one every time: from -1 to 1.
lamp get_body(lamp l, float place)
{
	l.position	+= l.arm * place;
	if (is_hanging(l))
		l.cone	= CONE;
	return l;
}

float get_much(lamp l, float dust)	// a tube has a whole wall of light under it, not a narrow cone
{
	return is_hanging(l) ? (any(l.arm != 0) ? 1.4 : 2.4) : l.pattern == NO_PATTERN && dust > OPEN ? 0.4 : 1;
}

// The cone has soft sides, and reaches down to the floor: with a real lamp hardly anything of it would be left there.
float get_shape(lamp l, float3 side, float distance)
{
	return is_hanging(l) ? smoothstep(CONE, lerp(CONE, 1, 0.7), dot(-side, l.axis)) * (1 + distance * 0.5) : 1;
}

// The part of the way of the eye that lies in the light of a lamp. x of around is where the way comes nearest to the
// lamp, y the square of how far away it still is there.
bool is_lit(lamp l, float3 way, float far, out float2 part, out float2 around)
{
	const float3 from	= eye - l.position;
	around.x	= -dot(from, way);
	around.y	= max(dot(from, from) - around.x * around.x, 0);
	const float inside	= l.range * l.range - around.y;
	part	= 0;
	if (inside <= 0)
		return false;
	part	= float2(max(around.x - sqrt(inside), 0.2), min(around.x + sqrt(inside), far));
	if (l.cone > 0.05)
	{
		const float along	= dot(way, l.axis);
		const float ahead	= dot(from, l.axis);
		const float a		= along * along - l.cone * l.cone;
		const float b		= along * ahead - l.cone * l.cone * dot(way, from);
		const float root	= b * b - a * (ahead * ahead - l.cone * l.cone * dot(from, from));
		if (root < 0 || abs(a) < 0.00001)
			return false;
		const float2 ends	= (-b + float2(-1, 1) * sqrt(root)) / a;
		const float first	= min(ends.x, ends.y);
		const float last	= max(ends.x, ends.y);
		if (a < 0)
		{
			if (ahead + along * (first + last) * 0.5 < 0)	// behind the lamp there is such a cone as well
				return false;
			part	= float2(max(part.x, first), min(part.y, last));
		}
		else if (along > 0)
			part.x	= max(part.x, last);
		else
			part.y	= min(part.y, first);
	}
	return part.y > part.x;
}

// One of the lamps, the more it can bring to this way, the more often, and a place in its light, the nearer to the
// lamp, the more often.
float3 get_lamps_on_way(float3 way, float far, float dust)
{
	float chosen	= -1;
	float sum		= 0;
	float random	= get_random().x;
	const float place	= get_random().x * 2 - 1;
	// where it is lit as angles seen from the lamp, the nearest place, and how far from the lamp that is
	float4 path		= 0;
	for (uint i = 0; i < lamp_count; ++i)
	{
		float2 part, around;
		if (!is_lit(get_body(lamps[i], place), way, far, part, around))
			continue;
		// near the lamp it is as bright as with a real one, not as even as the game has it on the surfaces
		const float bulb	= 0.04 + pow(0.09 * lamps[i].core, 2);
		const float away	= sqrt(around.y + bulb);
		const float2 angles	= atan((part - around.x) / away);
		const float weight	= get_much(lamps[i], dust) * dot(get_bright(lamps[i].color), 0.3333) *
			(0.23 * lamps[i].core * lamps[i].core + bulb) * (angles.y - angles.x) / away;
		if (weight <= 0)
			continue;
		sum	+= weight;
		const float share	= weight / sum;
		if (random < share)
		{
			chosen	= i;
			path	= float4(angles, around.x, away);
			random	/= share;
		}
		else
			random	= (random - share) / (1 - share);
	}
	if (chosen < 0)
		return 0;

	const lamp l		= get_body(lamps[uint(chosen)], place);
	const float t		= path.z + path.w * tan(lerp(path.x, path.y, get_random().y));
	const float3 at		= eye + way * t;
	const float3 to		= l.position - at;
	const float squared	= dot(to, to);
	const float distance	= sqrt(max(squared, 0.0001));
	const float3 side	= to / distance;
	const float window	= saturate(1 - pow(squared / (l.range * l.range), 2));
	const float3 light	= get_bright(get_beam(l, side) * window * window) * get_shape(l, side, distance) /
		max(dot(get_bright(l.color), 0.3333), 0.0001);
	if (!any(light > 0) || (distance > get_housing(l) && is_hidden(at, side, distance - get_housing(l))))
		return 0;
	// the dust shines, but does not take the light away: it hangs only where it is lit
	return light * sum * smoothstep(0, CLEAR, t) * min(get_phase(dot(way, side)), BLINDING) * get_haze(at, dust) *
		exp(-haze * t) * get_clear(at, side, distance);
}

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= extent))
		return;
	const float2 size	= get_size();
	const int2 pixel	= get_air_pixel(id.xy, size);
	const float3 p		= get_position(pixel, size);
	const float3 way	= normalize(p - eye);
	const float far		= get_air_way(p, depth[pixel]);
	seed				= uint3(id.xy, frame);

	const float start	= frac(get_noise(id.xy) + frame % 64 * 0.61803399);
	const float dust	= is_walled(eye + way * far * start, float3(0, 1, 0), 30) ? ROOM : OPEN;	// a tree is no roof

	float3 before, light = 0;
	const uint times	= recall_air(way, far, before) ? 1 : MORE;
	const uint sun_steps	= SUN_STEPS * times;
	for (uint i = 0; i < sun_steps && any(sun_color > 0); ++i)
	{
		const float t		= far * (i + start) / sun_steps;
		const float3 at		= eye + way * t;
		if (!is_hidden(at, to_sun, FAR))
			// what is left of it comes to the eye
			light	+= get_bright(sun_color) * get_phase(dot(way, to_sun)) * get_haze(at, dust) * exp(-haze * t) *
				get_sunshine(at);
	}
	// only against the sun, or it is a veil before all the land
	light	*= far / sun_steps * (dust > OPEN ? 1 : smoothstep(-0.2, 1, dot(way, to_sun)));
	light	/= 1 + dot(light, 0.3333) * 0.25 * pow(exposure[uint2(0, 0)], 2) / SUN_GLARE;
	const uint lamp_steps	= LAMP_STEPS * times;
	for (uint k = 0; k < lamp_steps; ++k)
	{
		const float3 lamps_light	= get_lamps_on_way(way, far, dust > OPEN ? dust : 1) * LAMPS *
			(dust > OPEN ? 1 : OUTSIDE);
		const float seen	= dot(lamps_light, 0.3333) * 0.25 * pow(exposure[uint2(0, 0)], 2);
		light	+= lamps_light / (1 + seen / GLARE) / lamp_steps;
	}
	air_out[id.xy]	= float4(light * 0.25, far);
}
