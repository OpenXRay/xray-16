// DX12: a corner of the interface, or with MENU of the triangle that covers all the screen.
#include "r5\interface.h"

struct corner		// FVF::TL
{
	float4	position;	// in pixels, half of one off as DX9 wanted it; IN_WORLD: ready for the rasterizer
	uint	color;
	float2	place;
};
StructuredBuffer<corner>	corners		: register(t0);

[RootSignature(ROOT)]
interface_point main(uint number : SV_VertexID)
{
	interface_point o;
#ifdef MENU
	o.place		= float2(number & 1, number >> 1) * 2;
	o.color		= 1;
	o.position	= float4(o.place.x * 2 - 1, 1 - o.place.y * 2, 0, 1);
#else
	const corner c		= corners[first + number];
	const float2 at		= (c.position.xy + 0.5) / size;
	o.place		= c.place;
	// D3DCOLOR
	o.color		= float4((c.color >> 16) & 255, (c.color >> 8) & 255, c.color & 255, c.color >> 24) / 255.0;
	if (mode & (DOUBLED | FOURFOLD))
		o.color	= float4(o.color.rgb * ((mode & DOUBLED) ? 2 : 4), 1);
	o.position	= (mode & IN_WORLD) ? c.position : float4(at.x * 2 - 1, 1 - at.y * 2, c.position.zw);
#endif
	return o;
}
