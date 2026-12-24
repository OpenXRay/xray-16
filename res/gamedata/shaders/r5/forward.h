// What the shaders of CForward share: the bindings, what the game knows of the frame, and what goes from the corners to
// the pixels.
#define ROOT "RootConstants(num32BitConstants=6, b0), CBV(b1), SRV(t0, visibility=SHADER_VISIBILITY_VERTEX), " \
	"SRV(t1, visibility=SHADER_VISIBILITY_VERTEX), " \
	"DescriptorTable(SRV(t2, numDescriptors=5, flags=DATA_VOLATILE)), " \
	"DescriptorTable(SRV(t0, space=1, numDescriptors=unbounded, flags=DESCRIPTORS_VOLATILE)), " \
	"StaticSampler(s0, filter=FILTER_ANISOTROPIC, maxAnisotropy=8), " \
	"StaticSampler(s1, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_CLAMP, " \
	"addressV=TEXTURE_ADDRESS_CLAMP), " \
	"StaticSampler(s2, filter=FILTER_ANISOTROPIC, maxAnisotropy=8, addressU=TEXTURE_ADDRESS_CLAMP, " \
	"addressV=TEXTURE_ADDRESS_CLAMP), " \
	"StaticSampler(s3, filter=FILTER_MIN_MAG_MIP_LINEAR)"

cbuffer draw : register(b0)		// CForward::SDraw
{
	uint	first;				// corner
	uint	base;				// textures
	uint	ripples;			// the normals of the water
	uint	bend;				// how it bends what is seen through it
	uint	foam;
	uint	mode;
};
// in mode, of all but water: by the light in the air, it does not shine by itself
static const uint	LIT			= 1;
static const uint	IN_HANDS	= 2;
static const uint	NO_BACK		= 4;	// only the side turned to the eye is drawn
static const uint	NO_FRONT	= 8;	// only the other one
static const uint	HARD		= 16;	// it does not fade where it touches something
static const uint	TRIANGLES	= 32;	// not quads
static const uint	FADES		= 64;	// a beam of light: from the side it is not there
static const uint	FOGGED		= 128;
static const uint	GLASS		= 256;	// where it is clear the sky is seen in it
static const uint	FARTHEST	= 512;	// behind everything, as the sun
static const uint	NEAREST		= 1024;	// before everything: the lens of the eye shows it
// it has no texture: a doorway that is so far away that the room behind it is not drawn
static const uint	PLAIN		= 2048;
static const uint	COLORLESS	= 4096;	// its texture tells only how much of it there is: particle_alphaonly.ps
static const uint	SOFT		= 1;	// of water: the ground is seen through it

cbuffer frame : register(b1)	// CForward::SParams; the names that watermove.h asks for are those of the game
{
	float4x4	m_view_project;	// shifted as the scene of this frame
	float4x4	m_hands_project;
	float3		eye_position;
	float		mip_bias;
	float2		size;
	float		fog_near;
	float		fog_far;
	float3		fog_color;
	float		water_light;
	float4		timers;
	float4		water_wind;
	float3		ambient;
	float		moment;			// grows with every frame if the frames are gathered
	float3		hemi_color;
	float		unused1;
	float3		sun_color;
	float		unused2;
	float3		sun_way;
	float		unused3;
	float3		horizon;		// the sky over it as the eye sees it, on the average of all sides
	float		unused4;
};

Texture2D<float>	depth			: register(t2);
Texture2D<float4>	position_in		: register(t3);	// the distance along the view is in z, 0 is the sky
Texture2D<float>	exposure		: register(t4);
Texture2D<float4>	mirror			: register(t5);	// what the rays see in the water
Texture2D<float4>	smoke			: register(t6);	// the light in the air: smoke.h
Texture2D<float4>	textures[]		: register(t0, space1);

SamplerState	smooth_wrap		: register(s0);
SamplerState	linear_clamp	: register(s1);
SamplerState	smooth_clamp	: register(s2);
SamplerState	linear_wrap		: register(s3);

struct particle_point
{
	float2	place		: TEXCOORD0;	// in the texture
	float	distance	: TEXCOORD1;	// along the view
	float	clear		: TEXCOORD2;	// 0 is all fog
	float4	color		: COLOR0;
	float3	from_eye	: TEXCOORD3;
	float4	position	: SV_Position;
};

struct water_point
{
	float2	place		: TEXCOORD0;
	float4	places		: TEXCOORD1;	// two of the ripples, they move against each other
	float3	right		: TEXCOORD2;	// lines of the matrix from the texture to the world
	float3	up			: TEXCOORD3;
	float3	ahead		: TEXCOORD4;
	float3	from_eye	: TEXCOORD5;
	float3	light		: COLOR0;
	float	clear		: COLOR1;		// 0 is all fog
	float4	position	: SV_Position;
};

float4 unpack_color(uint color)	// D3DCOLOR
{
	return float4((color >> 16) & 255, (color >> 8) & 255, color & 255, color >> 24) / 255.0;
}

float4 get_texel(uint number, SamplerState smooth, float2 place)
{
	return textures[number].SampleBias(smooth, place, mip_bias);
}

float get_clear(float distance)
{
	return saturate(1 - (distance - fog_near) / (fog_far - fog_near));
}

// There is no depth buffer here: true if something of the scene is before it.
bool is_covered(float4 position)
{
	return position.z > depth[uint2(position.xy)];
}

// How far behind it the scene goes on, along the view.
float get_room(float4 position, float distance)
{
	const float behind	= position_in[uint2(position.xy)].z;
	return behind > 0 ? behind - distance : 100000;
}
