// DX12: a corner of the level, as deffer_base_bump.vs and deffer_base_flat.vs have it. TREE, TREE_HOLES: of a tree, as
// deffer_tree_*.vs. GRASS: of a tuft, as deffer_detail_*_flat.vs. MODEL, MODEL_HOLES: of who lives there, bent by the
// bones, as deffer_model_*.vs with skin.h.
#include "r5\deferred.h"

// LOD: of a picture that stands for a far tree, as lod.vs.
struct tuft						// CDetailManager::STuft
{
	float4	to_world[3];
	float4	light;
};
#ifdef MODEL
StructuredBuffer<float4>	bones	: register(t1);	// three rows for every bone, from the model to the world

// packed: the bones and their weights, SModelTriangles::SCorner.
float3x4 get_place(uint2 packed, uint first)
{
	float3x4 place	= 0;
	float rest		= 1;
	for (uint i = 0; i < 4; ++i)
	{
		const float weight	= i < 3 ? ((packed.y >> i * 8) & 0xff) / 255.0 : rest;
		const uint bone		= first + ((packed.x >> i * 8) & 0xff) * 3;
		rest	-= weight;
		place	+= weight * float3x4(bones[bone], bones[bone + 1], bones[bone + 2]);
	}
	return place;
}
#else
StructuredBuffer<tuft>	tufts	: register(t1);
#endif

float calc_cyclic(float x)		// common_functions.h
{
	const float moment	= frac(x) * sqrt(2.0) - sqrt(0.5);
	return moment * moment * 4 - 1;
}

// Of a surface without bumps: deferred.ps gets it back from there.
void set_normal(float3 n, inout surface_point o)
{
	o.right			= float3(0, 0, n.x);
	o.up			= float3(0, 0, n.y);
	o.ahead			= float3(0, 0, n.z);
}

[RootSignature(ROOT)]
surface_point main(uint number : SV_VertexID, uint copy : SV_InstanceID)
{
#if defined(LOD)
	static const uint	QUAD[6]	= { 0, 1, 2, 3, 2, 1 };		// CBackend::QuadIB
	const uint at		= first + (copy * 4 + QUAD[number]) * stride;
#else
	const uint at		= first + number * stride;
#endif
	float3 p			= asfloat(corners.Load3(at));
#if defined(LOD)
	// FLOD::_hw: two places, two normals, the light, two of the texture, and two colours with how much sky there is
	const float4 light	= unpack_color(corners.Load(at + 48));
	const float share	= light.w;		// of the second picture
	p	= lerp(p, asfloat(corners.Load3(at + 12)), share);
	// L_SCALE
	const float above	= lerp(unpack_color(corners.Load(at + 68)).w, unpack_color(corners.Load(at + 72)).w, share) *
		3.1;
	surface_point o;
	o.place			= asfloat(corners.Load2(at + 52));
	o.light_place	= asfloat(corners.Load2(at + 60));
	o.to_eye		= float4(mul(m_view, float4(p, 1)).xyz, above);
	o.right			= float3(light.z, share, 0);
	o.up			= 0;
	o.ahead			= 0;
	o.position		= mul(m_view_project, float4(p, 1));
	return o;
#elif defined(GRASS)
	const tuft t		= tufts[first_tuft + copy];
	const float3 blade	= asfloat(corners.Load3(at + place_offset));		// the texture, and how high it is on it
	p	= float3(dot(t.to_world[0], float4(p, 1)), dot(t.to_world[1], float4(p, 1)), dot(t.to_world[2], float4(p, 1)));
	const float3 root	= float3(t.to_world[0].w, t.to_world[1].w, t.to_world[2].w);
	if (mode & SWAYS)
		p.xz	+= tuft_wind * (p.y - root.y) * calc_cyclic(tuft_wave.w + dot(p, tuft_wave.xyz)) * blade.z;
	// a tuft is lit as a hill is
	const float3 n		= mul((float3x3)m_view, normalize(p - root + float3(0, 0.75, 0)));
	surface_point o;
	o.place			= blade.xy;
	o.light_place	= 0;
	o.to_eye		= float4(mul(m_view, float4(p, 1)).xyz, t.light.w);
	o.position		= mul(m_view_project, float4(p, 1));
	set_normal		(n, o);
	return o;
#else
	const uint3 colors	= corners.Load3(at + 12);
	const float4 normal	= unpack_color(colors.x), tangent = unpack_color(colors.y), binormal = unpack_color(colors.z);
	surface_point o;
#if defined(MODEL)
	const uint2 packed		= corners.Load2(at + 32);
	const float3x4 to_world	= get_place(packed, first_bone);
	const float3 p_before	= mul(get_place(packed, first_bone_before), float4(p, 1));
	o.before		= mul(m_before, float4(p_before, 1)).xyw;
	o.to_eye_before	= p_before - eye_before;
	p				= mul(to_world, float4(p, 1));
	o.place			= asfloat(corners.Load2(at + place_offset));
	const float3 upright	= mul((float3x3)to_world, normal.xyz * 2 - 1);
	const float sky_here	= saturate(dot(select(upright < 0, sky_back, sky), abs(upright)));
	const float3x3 turned	= mul((float3x3)m_view, (float3x3)to_world);
#elif defined(TREE)
	static const float	QUANT	= 1 / 2048.0;	// FTreeVisual_quant
	p	= float3(dot(to_world[0], float4(p, 1)), dot(to_world[1], float4(p, 1)), dot(to_world[2], float4(p, 1)));
	if (mode & SWAYS)
	{
		// the leaves tremble, all of the tree leans
		const float above	= max(p.y - ground, 0);
		p.xz	+= wind * calc_cyclic(wave.w + dot(p, wave.xyz)) * above * load_place(at + place_offset + 4).x * QUANT +
			lean * above;
	}
	o.place			= load_place(at + place_offset) * QUANT;
	const float sky_here	= normal.w * hemi.x + hemi.y;
	const float3x3 turned	= mul((float3x3)m_view, float3x3(to_world[0].xyz, to_world[1].xyz, to_world[2].xyz));
#else
	o.place			= load_level_place(at, tangent.w, binormal.w);
	const float sky_here	= normal.w;
	const float3x3 turned	= (float3x3)m_view;
#endif
	o.position		= mul(m_view_project, float4(p, 1));
	o.to_eye		= float4(mul(m_view, float4(p, 1)).xyz, sky_here);
	o.light_place	= (mode & LIGHT_MAP) ? load_place(at + light_offset) / 32768.0 : 0;
	const float3 n	= normal.xyz * 2 - 1, t = tangent.xyz * 2 - 1, b = binormal.xyz * 2 - 1;
	const float3x3 to_view	= mul(turned, float3x3(t.x, b.x, n.x, t.y, b.y, n.y, t.z, b.z, n.z));
	o.right			= to_view[0];
	o.up			= to_view[1];
	o.ahead			= to_view[2];
	return o;
#endif
}
