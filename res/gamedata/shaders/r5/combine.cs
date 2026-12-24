// DX12: the light and the surfaces come together, then the fog, and behind it the sky. What combine_1.ps does for R4,
// with the light from around and the reflections of the rays, and without anything that shines by itself.
#include "r5\found.h"
#include "r5\tone.h"

static const uint	LAMPS	= 1;			// in layer: the rays have done them, CRayTracer::Combine
static const uint	SUN		= 2;
static const uint	BOUNCE	= 4;

float3 get_small_sky(float3 way)
{
	const float3 color	= sky_color * lerp(get_sky_colour(sky.x, sky.z, way), get_sky_colour(sky.y, sky.w, way),
		sky_weight);
	return color * color;
}

[RootSignature(ROOT)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	const float2 size	= get_size();
	if (any(id.xy >= uint2(size)))
		return;
	const float3 p			= get_position(id.xy, size);
	const float distance	= length(p - eye);
	const float3 look		= (p - eye) / distance;
	const float3 behind		= get_background(look) * exposure[uint2(0, 0)];
	if (depth[id.xy] >= 1)
	{
		frame_out[id.xy]	= float4(behind, 1);
		return;
	}
	const float3 normal		= normalize(surface_in[id.xy].xyz);
	float hemi;
	stuff s					= get_stuff(id.xy, hemi);

	// what shines in the surface
	const float4 seen		= mirror_in[id.xy].a >= 4 ? 0 : mirror_in[id.xy];	// that is of a glass before it
	const float wet			= max(seen.a - 2, 0);
	const float puddle		= wet > 0 ? 0 : saturate(seen.a - 1);	// above 1 it is a puddle, not the surface itself
	const float is_mirror	= wet > 0 ? get_film(s.kind, albedo[id.xy].a, wet) : puddle > 0 ? 0 : seen.a;
	// earth, stone, wood and cloth soak the water up: they get darker and their colour deeper. On the others it only
	// lies
	const bool is_porous	= s.falloff < 1;
	s.color					= lerp(s.color, is_porous ? 0.6 * pow(s.color, 1.25) : s.color * 0.85, wet);
	s.rough					= lerp(s.rough, min(s.rough, 0.5), wet);

	float4 lit				= get_bright(light_in[id.xy]);
	if (layer & LAMPS)
		lit	+= lamp_sum[id.xy] * float4(lamp_share[id.xy].rgb, dot(lamp_share[id.xy].rgb, 0.3333));
	if (layer & SUN)
		lit	+= float4(get_bright(sun_color) * pow(saturate(dot(normal, to_sun)), s.falloff * 2),
			dot(get_bright(sun_color), 0.3333) * get_shine(s, normal, look, to_sun, 0.005))
			* (1 - sun_shadow[id.xy]) * get_sunshine(p);

	// from all around: to the surface, and from where it mirrors
	float3 around, mirrored;
	if (layer & BOUNCE)
	{
		// not from a sky that may be behind the wall
		around		= bounce_in[id.xy].rgb;
		mirrored	= around * bounce_in[id.xy].a;
	}
	else
	{
		float3 back	= reflect(look, normal);
		back.y		= back.y * 2 - 1;	// fake remapping of hmodel.h
		around		= get_bright(get_small_sky(normal) * hemi + ambient);
		mirrored	= get_bright(get_small_sky(back)) * hemi;
	}
	if (wet <= 0)
		mirrored	= lerp(mirrored, get_bright(seen.rgb), is_mirror);
	const float3 shine		= s.front * lit.rgb / max(dot(lit.rgb, 0.3333), 0.00001) * lit.a * gloss_factor *
		gloss_factor;
	float3 reflects	= get_reflected(s, dot(-look, normal));
	mirrored		*= reflects;
	if (wet > 0)
	{
		// the water lies even over the grain, and all around is seen in it. It shows as far as there is any: a surface
		// that soaks it up is no mirror, not even aslant
		s.rough		= 0.05;
		s.front		= max(s.front, 0.05);
		const float3 water	= get_reflected(s, dot(-look, normal));
		mirrored	= lerp(mirrored, water * get_bright(seen.rgb), is_mirror);
		reflects	= lerp(reflects, water, is_mirror);
	}
	float3 color	= sqrt(get_bright(s.color) * (1 - reflects) * (lit.rgb + around) + shine + mirrored);

	if (puddle > 0)
	{
		// the ground is darker under the water
		color	= lerp(color * lerp(1, 0.45, puddle), seen.rgb, get_reflected(-look.y) * puddle);
	}

	// into the fog, and with it into the sky
	const float far		= saturate((distance - fog_near) / (fog_far - fog_near));
	color				= lerp(color, get_fog(look), far) * exposure[uint2(0, 0)];
	frame_out[id.xy]	= float4(lerp(get_pressed(color), behind, far * far), far * far);
}
