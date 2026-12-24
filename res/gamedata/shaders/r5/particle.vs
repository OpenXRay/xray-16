// DX12: a corner of a particle, four of them make one, or of a triangle: all that CForward draws but the water.
#include "r5\forward.h"

struct corner		// FVF::LIT
{
	float3	position;
	uint	color;
	float2	place;
};
StructuredBuffer<corner>	corners		: register(t0);

[RootSignature(ROOT)]
particle_point main(uint number : SV_VertexID)
{
	static const uint	ORDER[6]	= { 0, 1, 2, 3, 2, 1 };		// of QuadIB
	static const float	HANDS_DEPTH	= 0.02;		// CRender::rmNear
	const corner c		= corners[first + ((mode & TRIANGLES) ? number : number / 6 * 4 + ORDER[number % 6])];
	particle_point o;
	o.position	= mul((mode & IN_HANDS) ? m_hands_project : m_view_project, float4(c.position, 1));
	o.distance	= o.position.z;
	if (mode & IN_HANDS)
		o.position.z	*= HANDS_DEPTH;
	if (mode & FARTHEST)
		o.position.z	= o.position.w;
	if (mode & NEAREST)
		o.position.z	= 0;
	o.clear		= (mode & (FOGGED | PLAIN)) ? get_clear(o.position.w) : 1;
	o.place		= c.place;
	o.color		= unpack_color(c.color);
	o.from_eye	= c.position - eye_position;
	if (mode & FADES)
	{
		const uint begin	= first + number / 3 * 3;
		const float3 a		= corners[begin].position;
		const float3 normal	= cross(corners[begin + 1].position - a, corners[begin + 2].position - a);
		o.color.a	*= abs(dot(normalize(normal), normalize(c.position - eye_position)));
	}
	return o;
}
