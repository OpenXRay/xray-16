// What the passes at the end of the frame share: CPostProcess.
#define ROOT \
	"CBV(b0), " \
	"DescriptorTable(SRV(t0, numDescriptors=15, flags=DATA_VOLATILE), UAV(u0, numDescriptors=8)), " \
	"DescriptorTable(SRV(t0, space=1, numDescriptors=unbounded, flags=DESCRIPTORS_VOLATILE)), " \
	"StaticSampler(s0, filter=FILTER_MIN_MAG_LINEAR_MIP_POINT, addressU=TEXTURE_ADDRESS_CLAMP, " \
	"addressV=TEXTURE_ADDRESS_CLAMP), " \
	"StaticSampler(s1, filter=FILTER_MIN_MAG_MIP_POINT, addressU=TEXTURE_ADDRESS_CLAMP, " \
	"addressV=TEXTURE_ADDRESS_CLAMP), " \
	"StaticSampler(s2, filter=FILTER_MIN_MAG_MIP_LINEAR)"

static const float	HDR			= 9;	// def_hdr in common_defines.h: what is bright is kept divided by it
static const uint	GLOW_SIZE	= 256;	// BLOOM_size_X and Y
static const float	FAR			= 0.99999;	// the sky is behind this depth
static const float	HUD			= 0.02;	// the weapon in the hands lies before this one, CRender::rmNear

cbuffer params : register(b0)	// CPostProcess::SParams
{
	float2	size;				// of the scene
	float	threshold;			// of what glows
	float	has_distortion;
	float4	weights[4];			// of the blur along x and along y: 1 to 4 steps away, 5 to 7 and the middle
	float4	focus;				// near, sharp, far, and where the sky is
	float	focus_kernel;		// 0: all is sharp
	float	adaptation;			// of the eye, for this frame
	float	middle_gray;
	float	adapts;				// how far the eye adapts at all
	float	low_luminance;
	float	noise_level;		// of its texture
	float	is_double;
	float	sharpness;			// 0 to 1: what the smoothing has taken away is given back
	float4	color;				// multiplies, and in w what is left without the noise
	float4	gray;				// what makes the brightness, and in w how much colour stays
	float4	brightness;			// is added
	float4	noise_place;		// where it begins and how far it goes over the frame
	float4	first_place;		// the same for the picture, and for the second one of a double view
	float4	second_place;
	float4x4	m_unproject;	// from the screen to the way from the eye, the shift of this frame is in it
	float4x4	m_previous;		// from the world to the screen of the last frame, without its shift
	float3	eye;
	uint	is_fresh;			// there is no last frame
	float2	jitter;				// how far the scene was shifted in this frame, in pixels
	uint	is_smooth;			// or the picture goes on as it is
	uint	has_motion;
	float3	eye_previous;
	uint	has_air;
	float2	window;				// the finished picture has that many pixels, as many as the scene or more
	float	contrast;			// 1 leaves the picture as it is
	float	glow_share;			// how much of what is bright spreads around it
	uint	has_drops;
	float	cm_influence;		// how much of the picture comes out of the colour maps, 0: they are not there
	float	cm_interpolate;		// from the first of them to the second
	float	mblur;				// the share of a frame that the shutter is open, 0: nothing leaves a trace
	uint2	cm_pictures;		// both of them
};

Texture2D<float4>	image			: register(t0);	// smooth, if it shall be, and as big as the window
Texture2D<float4>	motion			: register(t1);	// deferred.ps
Texture2D<float4>	distortion		: register(t2);
Texture2D<float4>	position		: register(t3);	// the distance along the view is in z, 0 is the sky
Texture2D<float4>	noise			: register(t4);
Texture2D<float4>	glow			: register(t5);
Texture2D<float4>	glow_between	: register(t6);
Texture2D<float>	luminance		: register(t7);	// of 8 by 8 parts of the frame
Texture2D<float4>	rough			: register(t8);	// with the light in the air, but not smooth yet
Texture2D<float>	depth			: register(t9);
// the smooth picture of the last frame; how many frames it was gathered
Texture2D<float4>	history			: register(t10);
Texture2D<float>	history_distance	: register(t11);	// from the eye, in the last frame
// the light in it, a small picture; how far the eye looks through it
Texture2D<float4>	air				: register(t12);
Texture2D<float4>	drawn			: register(t13);	// the frame as the rays and CForward have left it
// the rain alone, particle.ps; in w how much of the picture it covers
Texture2D<float4>	drops			: register(t14);
// colour maps: from the left to the right what black, grey and white turn into
Texture2D<float4>	pictures[]		: register(t0, space1);
RWTexture2D<float4>	glow_out		: register(u0);
RWTexture2D<float4>	glow_between_out	: register(u1);
RWTexture2D<float>	luminance_out	: register(u2);
RWTexture2D<float>	exposure		: register(u3);
RWTexture2D<float4>	finished		: register(u4);
RWTexture2D<float4>	history_out		: register(u5);
RWTexture2D<float>	history_distance_out	: register(u6);
RWTexture2D<float4>	rough_out		: register(u7);

SamplerState	linear_clamp	: register(s0);
SamplerState	point_clamp		: register(s1);
SamplerState	linear_wrap		: register(s2);

float3 get_world(int2 pixel, float distance)
{
	const float2 place	= (pixel + 0.5) / size;
	const float4 p		= mul(m_unproject, float4(place.x * 2 - 1, 1 - place.y * 2, distance, 1));
	const float3 way	= p.xyz / p.w;
	return eye + (distance < FAR ? way : way * 1000);
}

// What moves by itself has told where it was: the way on the screen, and how far from the eye. Something else may have
// been drawn over it.
bool find_motion(int2 pixel, float distance, out float3 found)
{
	const float4 told	= has_motion ? motion[pixel] : 0;
	found	= told.xyz;
	return told.w > 0 && (distance < HUD || abs(length(get_world(pixel, distance) - eye) - told.w) <
		told.w * 0.02 + 0.02);
}

// How far what is seen in this pixel has come since the last frame, in parts of the screen.
float2 get_way(int2 pixel, float distance)
{
	float3 found;
	if (find_motion(pixel, distance, found))
		return found.xy;
	if (distance < HUD)
		return 0;
	const float4 before	= mul(m_previous, float4(get_world(pixel, distance), 1));
	if (before.w <= 0)
		return 2;
	return (pixel + 0.5 - jitter) / size - float2(before.x / before.w * 0.5 + 0.5, 0.5 - before.y / before.w * 0.5);
}
