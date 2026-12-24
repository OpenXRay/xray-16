// What goes from the corners of a mark to its pixels.
#include "r5\deferred.h"

struct mark_point
{
	float2	place		: TEXCOORD0;
	float4	color		: TEXCOORD1;	// what the mark fades to, and in w how far it has: its age
	float4	position	: SV_Position;
};
