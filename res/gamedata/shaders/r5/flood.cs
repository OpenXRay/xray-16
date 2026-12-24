// DX12: where the rain gathers around the eye. GROUND: how high the land lies that it falls on, by rays from above, and
// as much water on it as there can be. Then it sinks, step by step: it lies no higher than beside it, unless the ground
// does. So it stands level in every hollow, up to the place where it runs out, and leaves the slopes.
#include "r5\bounce.h"

#ifdef GROUND
static const float	FAR_BELOW	= -10000;

// How high the first thing lies that is under this place.
float get_ground(float3 place, float reach)
{
	RayQuery<RAY_FLAG_CULL_NON_OPAQUE> query;		// the crown of a tree holds no water
	query.TraceRayInline(scene, RAY_FLAG_NONE, LEVEL, get_ray(place, float3(0, -1, 0), reach));
	query.Proceed();
	return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? place.y - query.CommittedRayT() : FAR_BELOW;
}

// A beam or a pipe: there is nothing on either side of it. The water runs down from it and lies on the floor below.
bool is_narrow(float3 place)
{
	static const float2	SIDES[4]	= { float2(0.6, 0), float2(0, 0.6), float2(0.42, 0.42), float2(0.42, -0.42) };
	for (int i = 0; i < 4; ++i)
	{
		const float3 side	= float3(SIDES[i].x, 0.1, SIDES[i].y);
		if (get_ground(place + side, 0.6) == FAR_BELOW &&
			get_ground(place + side * float3(-1, 1, -1), 0.6) == FAR_BELOW)
			return true;
	}
	return false;
}
#endif

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	const int2 here		= int2(id.xy);
#ifdef GROUND
	static const float ABOVE = 80;
	const float2 place	= flood_corner + (here + 0.5) * FLOOD_STEP;
	float ground		= get_ground(float3(place.x, eye.y + ABOVE, place.y), 300);
	// its underside is one more
	for (int i = 0; i < 4 && ground > eye.y + 0.3 && is_narrow(float3(place.x, ground, place.y)); ++i)
		ground	= get_ground(float3(place.x, ground - 0.02, place.y), 300);
	if (ground != FAR_BELOW)
		ground	+= get_grain(place);
	ground_out[here]	= ground;
	flood_out[here]		= ground + (any(here == 0) || any(here == FLOOD_SIZE - 1) ? 0 : FLOOD_DEPTH);
#else
	float lowest = flood_out[here];
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x)
			lowest	= min(lowest, flood_out[clamp(here + int2(x, y), 0, FLOOD_SIZE - 1)]);
	flood_out[here]		= max(ground_out[here], lowest);
#endif
}
