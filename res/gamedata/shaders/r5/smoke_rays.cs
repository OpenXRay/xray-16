// DX12: how much light comes from all sides into every cell of the air before the eye: smoke.h. In every frame half of
// the cells ask from a new place for the sun, one of the lamps, and what lies on a random side; the frames are
// gathered.
#include "r5\found.h"
#include "r5\smoke.h"

static const float	ASLANT		= 0.5;	// a puff is lit from one side and seen from another
static const float	BRIGHTEST	= 4;
static const float	MAX_FRAMES	= 16;
static const uint	RAYS_NEW	= 4;	// where nothing is known yet
static const uint	FRESH		= 1;	// layer: the last frame has left nothing, CRayTracer::RenderSmoke
// a lamp went on just now, or off again: what is known counts little, and all the cells ask
static const uint	FLASH		= 2;

// Out there in the world, but not behind what stands in the way: there is no smoke to be seen.
float3 get_air(float2 place, float distance, float2 size, bool is_seen)
{
	const float3 forward	= normalize(get_way_from_eye(0.5, 0.5));
	const float3 way		= get_way_from_eye(place, 0.5);
	const float3 step		= way / dot(way, forward);
	const int2 pixel		= int2(place * size);
	if (is_seen && depth[pixel] > HUD)
		distance	= min(distance, dot(get_way_from_eye(pixel, size), forward) * 0.97);
	return eye + step * distance;
}

float3 get_light_around(float3 at)
{
	float3 light	= get_lamps(at, 0) * ASLANT;
	if (any(sun_color > 0) && !is_hidden(at, to_sun, FAR))
		light	+= get_bright(sun_color) * ASLANT * get_sunshine(at);

	const float2 random	= get_random();
	const float z		= random.x * 2 - 1;
	float2 around;
	sincos(random.y * 6.2831853, around.y, around.x);
	const float3 way	= float3(around * sqrt(1 - z * z), z);
	place first;
	light	+= find(at, way, 4, first) ? get_light(first) * get_share(first) : get_sky(way);
	return min(light, BRIGHTEST);
}

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	const float2 size	= get_size();
	const uint2 tile	= id.xy / SMOKE_CELLS;
	const float3 cell	= float3(id.xy % SMOKE_CELLS, tile.y * SMOKE_COLUMNS + tile.x);
	seed				= uint3(id.xy, frame);

	float4 known		= 0;	// in alpha how many frames it was gathered
	const float4 screen	= mul(m_previous, float4(get_air((cell.xy + 0.5) / SMOKE_CELLS,
		get_smoke_distance(cell.z + 0.5), size, false), 1));
	const float2 before	= screen.xy / screen.w * float2(0.5, -0.5) + 0.5;
	if (!(layer & FRESH) && screen.w > 0 && all(before >= 0) && all(before < 1))
		known	= get_smoke(smoke_history, linear_wrap, before, screen.w);

	const bool is_new	= known.a < 1;
	const uint rays		= is_new ? RAYS_NEW : (layer & FLASH) ? 1 : (uint(cell.x + cell.y + cell.z) + frame) & 1;
	float3 light		= 0;
	for (uint i = 0; i < rays; ++i)
	{
		const float3 at	= cell + float3(get_random(), get_random().x);
		light	+= get_light_around(get_air(at.xy / SMOKE_CELLS, get_smoke_distance(at.z), size, true));
	}
	if (rays > 0)
	{
		const float frames	= is_new ? 1 : min(known.a + 1, (layer & FLASH) ? 2 : MAX_FRAMES);
		known	= float4(lerp(known.rgb, light / rays, 1 / frames), frames);
	}
	smoke_history_out[id.xy]	= known;
	// as the picture has it, not as brightness
	smoke_out[id.xy]			= float4(sqrt(known.rgb) * exposure[uint2(0, 0)], 1);
}
