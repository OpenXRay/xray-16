// DX12: a corner of the water, three of them make a triangle. CForward::LoadWater.
#include "r5\forward.h"
#include "shared\waterconfig.h"
#include "shared\watermove.h"
#include "r5\waves.h"

struct corner		// as the vertices of the level lie in level.geom
{
	float3	position;
	uint	normal;			// alpha: how much of the sky is seen from there
	uint	tangent;		// alpha, and that of the next one: the rest of uv
	uint	binormal;
	uint	color;			// alpha: how much of the sun
	uint	uv;				// two signed shorts
};
StructuredBuffer<corner>	corners		: register(t1);

[RootSignature(ROOT)]
water_point main(uint number : SV_VertexID)
{
	const corner c			= corners[first + number];
	const float4 normal		= unpack_color(c.normal);
	const float4 tangent	= unpack_color(c.tangent);
	const float4 binormal	= unpack_color(c.binormal);
	const float4 color		= unpack_color(c.color);
	const float3 N			= normal.xyz * 2 - 1;
	const float3 T			= tangent.xyz * 2 - 1;
	const float3 B			= binormal.xyz * 2 - 1;
	const float4 p			= move_water(float4(c.position, 1));
	water_point o;
	o.position	= mul(m_view_project, p);
	o.place		= (int2(c.uv << 16, c.uv) >> 16) + float2(tangent.w, binormal.w);
	o.place		*= 32.0 / 32768;
	o.places.xy	= watermove_tc(o.place * W_DISTORT_BASE_TILE_0, p.xz, W_DISTORT_AMP_0);
	o.places.zw	= watermove_tc(o.place * W_DISTORT_BASE_TILE_1, p.xz, W_DISTORT_AMP_1);
	o.right		= float3(T.x, B.x, N.x);
	o.up		= float3(T.y, B.y, N.y);
	o.ahead		= float3(T.z, B.z, N.z);
	o.from_eye	= p.xyz - eye_position;
	o.light		= color.rgb + hemi_color * (0.5 + 0.5 * N.y) * normal.w + sun_color * dot(N, -sun_way) * color.w +
		ambient;
	o.clear		= get_clear(o.position.w);
	return o;
}
