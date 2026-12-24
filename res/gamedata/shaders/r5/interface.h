// What the shaders of CInterface share: the bindings, and what goes from the corners to the pixels.
#define ROOT "RootConstants(num32BitConstants=6, b0), SRV(t0, visibility=SHADER_VISIBILITY_VERTEX), " \
	"DescriptorTable(SRV(t0, space=1, numDescriptors=unbounded, flags=DESCRIPTORS_VOLATILE), " \
	"visibility=SHADER_VISIBILITY_PIXEL), " \
	"StaticSampler(s0, filter=FILTER_ANISOTROPIC, maxAnisotropy=8), " \
	"StaticSampler(s1, filter=FILTER_ANISOTROPIC, maxAnisotropy=8, addressU=TEXTURE_ADDRESS_CLAMP, " \
	"addressV=TEXTURE_ADDRESS_CLAMP), " \
	"StaticSampler(s2, filter=FILTER_MIN_MAG_MIP_LINEAR, addressU=TEXTURE_ADDRESS_CLAMP, " \
	"addressV=TEXTURE_ADDRESS_CLAMP)"

cbuffer draw : register(b0)		// CInterface::SDraw
{
	float2	size;				// of the target
	uint	first;				// corner
	uint	base;				// textures
	uint	bend;				// what bends the menu; of what is in the world, the depth of the scene
	uint	mode;
};
static const uint	LETTERS		= 1;	// in mode: the texture has only their shape
static const uint	INVERTED	= 2;	// it is seen where its alpha is not
static const uint	FADED		= 4;	// its colour goes over into that of the corners
static const uint	PLAIN		= 8;	// there is no texture
// only its colours count, as in yuv2rgb.ps: CFilm has turned them into usual ones
static const uint	FILM		= 16;
static const uint	CLAMPED		= 32;	// it does not repeat
static const uint	BENT		= 64;	// the menu has something that bends it
static const uint	DOUBLED		= 128;	// the colour of the corners
static const uint	FOURFOLD	= 256;
static const uint	IN_WORLD	= 512;	// the corners are not on the screen, but as the eye sees them
static const uint	NOTHING		= 0xffffffff;	// in bend

Texture2D<float4>	textures[]		: register(t0, space1);

SamplerState	smooth_wrap		: register(s0);
SamplerState	smooth_clamp	: register(s1);
SamplerState	linear_clamp	: register(s2);

struct interface_point
{
	float2	place		: TEXCOORD0;	// in the texture
	float4	color		: COLOR0;
	float4	position	: SV_Position;
};
