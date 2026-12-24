// What the shaders of CDeferred share: the bindings and what goes from the corners to the pixels.
#define ROOT "RootConstants(num32BitConstants=24, b0), CBV(b1), SRV(t0, visibility=SHADER_VISIBILITY_VERTEX), " \
	"DescriptorTable(SRV(t0, space=1, numDescriptors=unbounded, flags=DESCRIPTORS_VOLATILE)), " \
	"RootConstants(num32BitConstants=20, b2, visibility=SHADER_VISIBILITY_VERTEX), SRV(t1, " \
	"visibility=SHADER_VISIBILITY_VERTEX), " \
	"StaticSampler(s0, filter=FILTER_ANISOTROPIC, maxAnisotropy=16), " \
	"StaticSampler(s1, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_CLAMP, " \
	"addressV=TEXTURE_ADDRESS_CLAMP)"

cbuffer draw : register(b0)		// CDeferred::SDraw
{
	uint	first;				// byte of the first corner
	uint	stride;
	uint	place_offset;		// of the texture, from the start of a corner
	uint	light_offset;		// and of the light map
	uint	base;				// textures
	uint	bump;
	uint	bump_rest;			// what the packing of the first one has lost: name#
	uint	detail;				// of the ground: how much there is of each of the four
	uint	detail_bump;
	uint	detail_bump_rest;
	uint	light_map;
	uint	mode;
	float	material;
	float	detail_scale;
	float2	heights;			// the lowest and the highest that there are in bump_rest
	uint4	grounds;			// four that the ground is mixed of, and their bumps
	uint4	ground_bumps;
};
static const uint	BUMP		= 1;	// in mode
static const uint	DETAIL		= 2;
static const uint	DETAIL_BUMP	= 4;
static const uint	LIGHT_MAP	= 8;	// it tells how much of the sky there is, not the corners
static const uint	PARALLAX	= 16;	// near: what is higher hides what lies behind it
static const uint	RELIEF		= 64;	// near: its heights are drawn, not only the light on them
// it has no bumps, bump_rest is its picture: what is dark in it, a window, a seam, lies deeper
static const uint	PAINTED		= 128;
static const uint	SWAYS		= 32;	// a tree, and not a car or a stone that is kept as one; grass near the eye

cbuffer frame : register(b1)	// CDeferred::SParams
{
	float4x4	m_view_project;	// shifted as the scene of this frame
	float4x4	m_view;
	float		mip_bias;
	float		height;			// that the bumps have in the texture: r2_parallax_h
	float		relief;			// how deep it is, in widths of the texture: r5_relief
	float		moment;			// number of the frame, below 0 if the frames are not gathered
	float4		wave;			// of the trembling leaves: how it goes through the world, and when it is
	float2		wind;			// how far they go
	float2		jitter;			// how far the scene is shifted, in pixels
	float2		size;
	float2		to_depth;		// what lies z metres along the view has the depth x + y / z
	float4x4	m_before;		// from the world to the screen of the last frame, without its shift
	float3		eye_before;
	float		unused4;
	float3		eye;
	float		unused5;
	float3		eye_ahead;		// where it looks
};

#if defined(MODEL_SHINE)
#	define SHINE
#endif
#if defined(MODEL_HOLES) || defined(MODEL_SHINE)
#	define MODEL
#endif
#if defined(TREE_HOLES)
#	define TREE
#endif
#if defined(HOLES) || defined(MODEL_HOLES) || defined(TREE_HOLES) || defined(GRASS)
#	define HAS_HOLES
#endif

#if defined(GRASS)
cbuffer tufts : register(b2)	// CDeferred::STufts
{
	float4	tuft_wave;			// as wave and wind of the leaves
	float2	tuft_wind;
	uint	first_tuft;
};
#elif defined(MODEL)
cbuffer body : register(b2)		// CDeferred::SBody
{
	float3	sky;				// how much of it comes from the sides of the world that the axes point to,
	uint	first_bone;
	float3	sky_back;			// and from the others
	uint	first_bone_before;	// of the last frame
};
#else
cbuffer tree : register(b2)		// CDeferred::STree
{
	float4	to_world[3];		// rows
	float2	hemi;				// what the corners say of the sky is multiplied by this, and that is added
	float2	lean;				// of all of the tree, for every metre above the ground
	float	ground;
	float3	unused2;
};
#endif

Texture2D<float4>	textures[]	: register(t0, space1);
SamplerState	smooth_wrap		: register(s0);
SamplerState	linear_clamp	: register(s1);

float4 get_texel(uint number, float2 place)
{
	return textures[NonUniformResourceIndex(number)].SampleBias(smooth_wrap, place, mip_bias);
}

ByteAddressBuffer	corners		: register(t0);

float4 unpack_color(uint color)		// D3DCOLOR
{
	return float4((color >> 16) & 255, (color >> 8) & 255, color & 255, color >> 24) / 255.0;
}

float2 load_place(uint at)			// two signed shorts
{
	const uint both	= corners.Load(at);
	return float2(int(both << 16) >> 16, int(both) >> 16);
}

// Of a corner of the level; what does not fit into the shorts lies beside the tangent and the binormal: unpack_tc_base
// in common.h.
float2 load_level_place(uint at, float tangent, float binormal)
{
	return (load_place(at + place_offset) + float2(tangent, binormal)) * (32.0 / 32768.0);
}

struct surface_point
{
	float2	place		: TEXCOORD0;
	float2	light_place	: TEXCOORD1;
	float4	to_eye		: TEXCOORD2;	// where it is as the eye sees it; in w how much of the sky there is
	// lines of the matrix from the bumps to the view; of a LOD how much of it there is, and of its second picture
	float3	right		: TEXCOORD3;
	float3	up			: TEXCOORD4;
	float3	ahead		: TEXCOORD5;
#ifdef MODEL
	float3	before		: TEXCOORD6;	// on the screen of the last frame: x, y and w
	float3	to_eye_before	: TEXCOORD7;
#endif
	float4	position	: SV_Position;
};
