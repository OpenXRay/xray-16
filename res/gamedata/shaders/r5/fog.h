// A volume of fog that the level brings: what its box and its pixels share.
#include "r5\forward.h"

struct volume	// CForward::SFog
{
	float3	right;		// from one side of the box to the other, as long as it is; the three are square to each other
	float	thickness;	// exp(-thickness) of the light comes through a metre of it
	float3	up;
	float	weight;		// from 1, it lies at the bottom, to -1, it hangs under the top
	float3	ahead;
	float	hill;		// metres, of a cloud in it
	float3	centre;
	float3	flow;		// metres a second
};

struct fog_point
{
	float3	place		: TEXCOORD0;	// in the box, from -0.5 to 0.5
	float3	from_eye	: TEXCOORD1;
	nointerpolation volume	fog	: VOLUME;
	float4	position	: SV_Position;
};

float3 get_place(volume v, float3 p)
{
	p	-= v.centre;
	return float3(dot(p, v.right) / dot(v.right, v.right), dot(p, v.up) / dot(v.up, v.up),
		dot(p, v.ahead) / dot(v.ahead, v.ahead));
}
