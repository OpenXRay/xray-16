// DX12: the light that comes to a surface from around. One ray to a random side: it brings the sky, or the colour of
// what it hits, as the sun, a lamp and the sky light it there.
#include "r5\found.h"

static const float	BRIGHTEST	= 3;	// a rare ray that finds more would only make a spot
static const float	BLURRED		= 4;	// level of the textures: the rays go to random places anyway

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= extent))
		return;
	bounce_a_out[id.xy]	= 0;
	way_a_out[id.xy]	= 0;
	if (!is_turn(id.xy))
		return;
	const int2 pixel	= get_pixel(id.xy);
	if (depth[pixel] >= 1)
		return;
	const float2 size	= get_size();
	const float3 p		= get_position(pixel, size);
	const float3 normal	= get_normal(p, pixel, size);
	seed				= uint3(id.xy, frame);

	// among leaves the light comes from all sides and through the nearest of them, but not through a wall
	const bool rough	= is_rough(p, normal, pixel, size);
	const float3 way	= rough ? normalize(get_way(normal) - normal * 1.001) : get_way(normal);
	const float3 origin	= !rough ? get_origin(p, normal) : is_walled(get_origin(p, way), way, 1) ? get_origin(p, way) :
		p + way;
	float3 light;
	place first;
	if (find(origin, way, BLURRED, first))
		light	= (get_light(first) + get_around(first, BLURRED)) * get_share(first);
	else
		light	= get_sky(way);
	light	= min(light, BRIGHTEST);
	bounce_a_out[id.xy]	= float4(light, 1);
	way_a_out[id.xy]	= float4(way, 1) * dot(light, 0.3333);
}
