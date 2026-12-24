// What the passes of CRayTracer share: the bindings, the way back from the depth to the world, and the ray itself.
#include "r5\noise.h"

#define ROOT "RootConstants(num32BitConstants=36, b0), SRV(t0), SRV(t4), SRV(t5), " \
	"DescriptorTable(SRV(t1, numDescriptors=3, flags=DATA_VOLATILE), UAV(u0, numDescriptors=3)), " \
	"DescriptorTable(SRV(t0, space=1, numDescriptors=unbounded, flags=DESCRIPTORS_VOLATILE)), " \
	"CBV(b1), SRV(t6), " \
	"DescriptorTable(SRV(t7, numDescriptors=29, flags=DATA_VOLATILE), UAV(u4, numDescriptors=22)), " \
	"DescriptorTable(SRV(t0, space=2, numDescriptors=unbounded, flags=DESCRIPTORS_VOLATILE)), " \
	"DescriptorTable(SRV(t0, space=3, numDescriptors=unbounded, flags=DESCRIPTORS_VOLATILE)), " \
	"SRV(t0, space=4), SRV(t1, space=4), " \
	"StaticSampler(s0, filter=FILTER_MIN_MAG_LINEAR_MIP_POINT)"

cbuffer params : register(b0)	// SRays in RayTracer.cpp
{
	// from the screen to the way from the eye; the engine's row vectors arrive here transposed
	float4x4	m_unproject;
	float3		eye;
	float		pixel_size;		// of a pixel in the world, one metre away from the eye
	float3		source;			// the way to the sun, or the place of a lamp
	float		source_size;	// tangent of the sun's angular radius, or the radius of a lamp; 0 is a point
	float3		axis;			// where a lamp shines
	float		cone;			// cosine of the angle around the axis that it lights
	float		range;			// how far the rays go
	uint		layer;			// which step of several this is
	uint2		corner;			// the part of the frame to work on: its first pixel
	uint2		extent;			// and its size
	uint		ray_count;		// from a pixel, up to RAYS
	// grows with every frame if the frames are gathered: each one sends the rays to other places
	uint		moment;
};

RaytracingAccelerationStructure	scene		: register(t0);
Texture2D<float>				depth		: register(t1);
// share of the source that is hidden, half of the penumbra in metres;
Texture2D<float2>				between_a	: register(t2);
Texture2D<float2>				between_b	: register(t3);	// the passes hand it on to each other in these two
RWTexture2D<float2>				between_a_out	: register(u0);
RWTexture2D<float2>				between_b_out	: register(u1);
RWTexture2D<unorm float>		shadow_out	: register(u2);	// of the sun

// What a mesh of the level is made of: CRayTracer::SSurface. Its line is the InstanceID and the index of the geometry
// together.
struct surface
{
	float3	albedo;			// of all its texture on the average
	uint	first_normal;	// one for every triangle
	uint	first_uv;		// three for every triangle
	uint	texture;		// which tells the holes
	float	uv_scale;
	uint	color;			// the texture itself, among colors
};
static const uint	MODEL	= 0x800000;	// InstanceID of the first model: models in bounce.h tell what they are made of
static const uint	GRASS	= 0x80;		// InstanceMask of the grass
static const uint	SHINING	= 0x20;		// of what shines by itself and casts no shadow: it is seen in a mirror
static const uint	PLAYER	= 0x10;		// of the player, while he looks out of his own eyes: only his shadow is seen
static const uint	REST	= 0x4f;		// and of all the others
static const uint	LEVEL	= 0x0f;		// of what stands still
struct face		// a triangle of a model: CRayTracer::SFace
{
	uint	uv[3];
	uint	normal;		// in the model, for one that never bends
	uint2	corners;	// three of 16 bits, vertices of its mesh
};
StructuredBuffer<uint>			uvs			: register(t4);	// two signed shorts
StructuredBuffer<surface>		surfaces	: register(t5);
StructuredBuffer<uint>			normals		: register(t6);	// two signed shorts, the octahedron
StructuredBuffer<face>			faces		: register(t0, space4);
StructuredBuffer<float3>		bent		: register(t1, space4);	// vertices of the models in the world: skinning.cs
Texture2D<float>				alphas[]	: register(t0, space1);
SamplerState					linear_wrap	: register(s0);

static const uint	RAYS	= 8;	// from a pixel, at most; so many places there are on a source
static const float	MAX_RADIUS	= 24;	// of the filter, pixels

float2 get_size()
{
	float2 size;
	depth.GetDimensions(size.x, size.y);
	return size;
}

// place: on the screen, from 0 to 1.
float3 get_way_from_eye(float2 place, float distance)
{
	const float4 p	= mul(m_unproject, float4(place.x * 2 - 1, 1 - place.y * 2, distance, 1));
	return p.xyz / p.w;
}

float3 get_way_from_eye(int2 pixel, float2 size)
{
	pixel		= clamp(pixel, int2(0, 0), int2(size) - 1);
	return get_way_from_eye((pixel + 0.5) / size, depth[pixel]);
}

float3 get_position(int2 pixel, float2 size)
{
	return eye + get_way_from_eye(pixel, size);
}

// Along the surface: of the two neighbours the nearer one, it lies on the same surface.
float3 get_slope(int2 pixel, int2 step, float2 size)
{
	const float3 way	= get_way_from_eye(pixel, size);
	const float3 a	= get_way_from_eye(pixel + step, size) - way;
	const float3 b	= way - get_way_from_eye(pixel - step, size);
	if (any(pixel < step))	// at the edge of the frame there is only one
		return a;
	return any(pixel + step >= int2(size)) || dot(b, b) < dot(a, a) ? b : a;
}

// Of the surface itself, not of its bump map; towards the eye.
float3 get_normal(float3 p, int2 pixel, float2 size)
{
	float3 normal	= normalize(cross(get_slope(pixel, int2(1, 0), size), get_slope(pixel, int2(0, 1), size)));
	return dot(normal, eye - p) < 0 ? -normal : normal;
}

// A step off the surface, the further the more: the depth gets coarser with distance.
float3 get_origin(float3 p, float3 normal)
{
	return p + normal * (0.01 + length(eye - p) * 0.0005);
}

// Looks around the pixel. True if not all there is in the same light; then half of the penumbra is there about so wide.
bool is_edge(Texture2D<float2> input, int2 pixel, out float width)
{
	static const float	RINGS[3]	= { 2, MAX_RADIUS * 0.3, MAX_RADIUS * 0.75 };
	const int2 first	= int2(corner);
	const int2 last		= int2(corner + extent) - 1;	// what lies outside is of another lamp
	const float2 centre	= input[pixel];
	float found	= centre.y > 0;
	bool edge	= false;
	width		= centre.y;
	for (uint i = 0; i < 12; ++i)
	{
		float2 way;
		sincos(i * 0.7853982, way.y, way.x);
		const float2 near	= input[clamp(int2(round(pixel + way * RINGS[i % 3])), first, last)];
		width		+= near.y;
		found		+= near.y > 0;
		edge		= edge || near.x != centre.x;
	}
	width		/= max(found, 1);
	return edge && found > 0;
}

// Ray number n of this pixel goes to this place on a disc of radius 1 across the way. The places lie on a spiral that
// covers it evenly, and any half of them in a row does too; when the frames have been through all of them, the spiral
// turns.
float3 get_place(uint n, uint2 pixel, float3 way)
{
	const float3 side	= normalize(cross(way, abs(way.y) < 0.9 ? float3(0, 1, 0) : float3(1, 0, 0)));
	const float3 up		= cross(side, way);
	const uint passed	= moment * ray_count + n;
	const uint i		= (uint(get_noise(pixel.yx + 17) * RAYS) + passed) * 5 % RAYS;
	const float turn	= get_noise(pixel) + passed / RAYS * 0.61803399;
	float2 on_disc;
	sincos(i * 2.3999632 + frac(turn) * 6.2831853, on_disc.y, on_disc.x);
	return (side * on_disc.x + up * on_disc.y) * sqrt((i + 0.5) / RAYS);
}

float2 get_shorts(uint packed)
{
	const int both	= int(packed);
	return float2(both << 16 >> 16, both >> 16);
}

// Unfolds what PackNormal of RayTracer.cpp has made; its length is not 1.
float3 get_normal(uint packed)
{
	const float2 flat	= get_shorts(packed) / 32767;
	float3 normal		= float3(flat, 1 - abs(flat.x) - abs(flat.y));
	if (normal.z < 0)
		normal.xy		= (1 - abs(normal.yx)) * float2(normal.x < 0 ? -1 : 1, normal.y < 0 ? -1 : 1);
	return normal;
}

float2 get_uv(face f, float2 place)
{
	// FACE_QUANT of RayTracer.cpp
	return (get_shorts(f.uv[0]) * (1 - place.x - place.y) + get_shorts(f.uv[1]) * place.x +
		get_shorts(f.uv[2]) * place.y) / 2048;
}

float2 get_uv(uint index, float scale)
{
	return get_shorts(uvs[index]) * scale;
}

float2 get_uv(surface s, uint triangle_index, float2 place)
{
	const uint first	= s.first_uv + triangle_index * 3;
	return get_uv(first, s.uv_scale) * (1 - place.x - place.y) + get_uv(first + 1, s.uv_scale) * place.x +
		get_uv(first + 2, s.uv_scale) * place.y;
}

// The shadow map cuts the leaves out by the same rule: def_aref in common_defines.h. In the picture the leaves tremble,
// for the rays the tree only leans: what a ray meets right at its start is the leaf that it comes from.
static const float	TREMBLE		= 0.05;
bool is_hole(uint mesh, uint triangle_index, float2 place, float along)
{
	const surface s	= surfaces[mesh];
	return along < TREMBLE || alphas[NonUniformResourceIndex(s.texture)].SampleLevel(linear_wrap,
		get_uv(s, triangle_index, place), 0) < 200.0 / 255.0;
}

RayDesc get_ray(float3 origin, float3 direction, float length)
{
	RayDesc ray;
	ray.Origin		= origin;
	ray.Direction	= direction;
	ray.TMin		= 0.001;
	ray.TMax		= length;
	return ray;
}

// Whether anything at all stands in the way: that is found sooner than what stands there first.
bool is_hidden(float3 origin, float3 direction, float length, uint what = REST)
{
	RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
	query.TraceRayInline(scene, RAY_FLAG_NONE, what, get_ray(origin, direction, length));
	while (query.Proceed())
		if (!is_hole(query.CandidateInstanceID() + query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
			query.CandidateTriangleBarycentrics(), query.CandidateTriangleRayT()))
			query.CommitNonOpaqueTriangleHit();
	return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}

// Whether something without holes stands there: leaves and nets do not count.
bool is_walled(float3 origin, float3 direction, float length)
{
	RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_NON_OPAQUE> query;
	query.TraceRayInline(scene, RAY_FLAG_NONE, LEVEL, get_ray(origin, direction, length));
	query.Proceed();
	return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}

// The way to what the ray hits first, 0 if nothing is there.
float trace(float3 origin, float3 direction, float length, uint what = REST)
{
	RayQuery<RAY_FLAG_NONE> query;
	query.TraceRayInline(scene, RAY_FLAG_NONE, what, get_ray(origin, direction, length));
	while (query.Proceed())
		if (!is_hole(query.CandidateInstanceID() + query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
			query.CandidateTriangleBarycentrics(), query.CandidateTriangleRayT()))
			query.CommitNonOpaqueTriangleHit();
	return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? query.CommittedRayT() : 0;
}
