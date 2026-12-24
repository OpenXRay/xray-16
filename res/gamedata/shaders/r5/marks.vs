// DX12: a corner of a mark, as effects_wallmark.vs. LEVEL: of one that has always been there, as wmark.vs.
#include "r5\marks.h"

[RootSignature(ROOT)]
mark_point main(uint number : SV_VertexID)
{
	const uint at	= first + number * stride;
	float3 p		= asfloat(corners.Load3(at));
	mark_point o;
#ifdef LEVEL
	const uint3 colors	= corners.Load3(at + 12);
	const float3 normal	= unpack_color(colors.x).xyz * 2 - 1;
	const float away	= length(eye - p);
	p		+= normal * 0.007;		// off the wall and towards the eye: wmark_shift in shared\wmark.h
	p		-= normalize(eye_ahead + normalize(p - eye)) * (0.003 + 0.008 * away);
	o.place	= load_level_place(at, unpack_color(colors.y).w, unpack_color(colors.z).w);
	o.color	= 0;
#else
	o.place	= asfloat(corners.Load2(at + 16));	// FVF::LIT
	o.color	= unpack_color(corners.Load(at + 12));
#endif
	o.position	= mul(m_view_project, float4(p, 1));
	return o;
}
