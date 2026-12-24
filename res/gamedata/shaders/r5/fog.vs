// DX12: the box of a volume of fog. Only the sides that are seen from within are drawn: so every look through it has
// one pixel, that of a player who stands in it too.
#include "r5\fog.h"

StructuredBuffer<volume>	volumes		: register(t0);

[RootSignature(ROOT)]
fog_point main(uint number : SV_VertexID)
{
	static const uint	ORDER[6]	= { 0, 1, 2, 3, 2, 1 };		// as in particle.vs
	const volume v		= volumes[first];
	const uint side		= number / 6;
	const uint corner	= ORDER[number % 6];
	const float end		= side < 3 ? -0.5 : 0.5;
	fog_point o;
	o.fog	= v;
	o.place[side % 3]		= end;
	o.place[(side + 1) % 3]	= (corner & 1) - 0.5;
	o.place[(side + 2) % 3]	= (corner >> 1) - 0.5;
	const float3 p	= v.centre + v.right * o.place.x + v.up * o.place.y + v.ahead * o.place.z;
	o.from_eye	= p - eye_position;
	o.position	= mul(m_view_project, float4(p, 1));
	if (get_place(v, eye_position)[side % 3] * end >= 0.25)	// seen from outside
		o.position	= float4(0, 0, -1, 1);
	return o;
}
