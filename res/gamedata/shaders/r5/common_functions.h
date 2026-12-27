#ifndef	common_functions_h_included
#define	common_functions_h_included

float Contrast(float Input, float ContrastPower)
{
     bool IsAboveHalf = Input > 0.5 ;
     float ToRaise = saturate(2*(IsAboveHalf ? 1-Input : Input));
     float Output = 0.5*pow(ToRaise, ContrastPower);
     Output = IsAboveHalf ? 1-Output : Output;
     return Output;
}

float3 viewDirToWorld(float3 viewDir)
{
    return float3(
        dot(viewDir, float3(m_V[0].x, m_V[1].x, m_V[2].x)),
        dot(viewDir, float3(m_V[0].y, m_V[1].y, m_V[2].y)),
        dot(viewDir, float3(m_V[0].z, m_V[1].z, m_V[2].z))
    );
}

float3 viewPosToWorld(float3 viewPos)
{
    return viewDirToWorld(viewPos) + eye_position;
}

float calc_fogging( float4 w_pos )      
{
	return dot(w_pos,fog_plane);         
}

float2 unpack_tc_base( float2 tc, float du, float dv )
{
		return (tc.xy + float2	(du,dv))*(32.f/32768.f);
}

float3 calc_sun_r1( float3 norm_w )    
{
	return L_sun_color*saturate(dot((norm_w),-L_sun_dir_w));                 
}

float3 calc_model_hemi_r1( float3 norm_w )
{
 return max(0,norm_w.y)*L_hemi_color.rgb;
}

float3 calc_model_lq_lighting( float3 norm_w )
{
	return L_material.x*calc_model_hemi_r1(norm_w) + L_ambient.rgb + L_material.y*calc_sun_r1(norm_w);
}

float3 	unpack_normal( float3 v )	{ return 2*v-1; }
float3 	unpack_bx2( float3 v )	{ return 2*v-1; }
float3 	unpack_bx4( float3 v )	{ return 4*v-2; }
float2 	unpack_tc_lmap( float2 tc )	{ return tc*(1.f/32768.f);	}
float4	unpack_color( float4 c ) { return c.bgra; }
float4	unpack_D3DCOLOR( float4 c ) { return c.bgra; }
float3	unpack_D3DCOLOR( float3 c ) { return c.bgr; }

float3   p_hemi( float2 tc )
{
	float4	t_lmh = s_hemi.Sample( smp_rtlinear, tc);
	return	t_lmh.a;
}

float   get_hemi( float4 lmh)
{
	return lmh.a;
}

float   get_sun( float4 lmh)
{
	return lmh.g;
}

float3	v_hemi(float3 n)
{
	return L_hemi_color.rgb*(.5f + .5f*n.y);
}

float3	v_sun(float3 n)                        	
{
	return L_sun_color*dot(n,-L_sun_dir_w);                
}

float3	calc_reflection( float3 pos_w, float3 norm_w )
{
    return reflect(normalize(pos_w-eye_position), norm_w);
}

#define USABLE_BIT_1                uint(0x00002000)
#define USABLE_BIT_2                uint(0x00004000)
#define USABLE_BIT_3                uint(0x00008000)
#define USABLE_BIT_4                uint(0x00010000)
#define USABLE_BIT_5                uint(0x00020000)
#define USABLE_BIT_6                uint(0x00040000)
#define USABLE_BIT_7                uint(0x00080000)
#define USABLE_BIT_8                uint(0x00100000)
#define USABLE_BIT_9                uint(0x00200000)
#define USABLE_BIT_10               uint(0x00400000)
#define USABLE_BIT_11               uint(0x00800000)
#define USABLE_BIT_12               uint(0x01000000)
#define USABLE_BIT_13               uint(0x02000000)
#define USABLE_BIT_14               uint(0x04000000)
#define USABLE_BIT_15               uint(0x80000000)
#define MUST_BE_SET                 uint(0x40000000)

float2 gbuf_pack_normal( float3 norm )
{
   float2 res;

   res.x  = norm.z;
   res.y  = 0.5f * ( norm.x + 1.0f ) ;
   res.y *= ( norm.y < 0.0f ? -1.0f : 1.0f );

   return res;
}

float3 gbuf_unpack_normal( float2 norm )
{
   float3 res;

   res.z  = norm.x;
   res.x  = ( 2.0f * abs( norm.y ) ) - 1.0f;
   res.y = ( norm.y < 0 ? -1.0 : 1.0 ) * sqrt( abs( 1 - res.x * res.x - res.z * res.z ) );

   return res;
}

float gbuf_pack_hemi_mtl( float hemi, float mtl )
{
   uint packed_mtl = uint( ( mtl / 1.333333333 ) * 31.0 );
	uint packed = ( MUST_BE_SET + ( uint( saturate(hemi) * 255.9 ) << 13 ) + ( ( packed_mtl & uint( 31 ) ) << 21 ) );

   if( ( packed & USABLE_BIT_13 ) == 0 )
      packed |= USABLE_BIT_14;

   if( (packed_mtl & uint( 16 )) != 0 )
      packed |= USABLE_BIT_15;

   return asfloat( packed );
}

float gbuf_unpack_hemi( float mtl_hemi )
{
	return float( ( asuint( mtl_hemi ) >> 13 ) & uint(255) ) * (1.0/254.8);
}

float gbuf_unpack_mtl( float mtl_hemi )
{
   uint packed       = asuint( mtl_hemi );
   uint packed_hemi  = ( ( packed >> 21 ) & uint(15) ) + ( ( packed & USABLE_BIT_15 ) == 0 ? 0 : 16 );
   return float( packed_hemi ) * (1.0/31.0) * 1.333333333;
}

#include "shared/pbr_brdf.h"
#include "shared/sky_ibl.h"
#include "shared/clustered_lighting.h"
#include "shared/sun_shadow.h"

float3 worldNormalToView(float3 N)
{
	return normalize(mul(float3x3(m_V[0].xyz, m_V[1].xyz, m_V[2].xyz), N));
}

float3 reconstruct_world_pos(float2 svPosXY, float depth, bool hud = false)
{
	float2 uv = svPosXY * screen_res.zw;
	float4 clip = float4(uv * 2.0 - 1.0, depth, 1.0);
	clip.y = -clip.y;
	float4 world = mul(m_InvVP, clip);
	float3 worldPos = world.xyz / world.w;
	if (hud)
		worldPos = mul(m_HudUnwarp, float4(worldPos, 1.0)).xyz;
	return worldPos;
}

f_forward output_forward_color(float3 albedo, float3 normal, float3 worldPos, float metallic, float roughness)
{
	f_forward res;
	res.color = float4(albedo, 1.0);
	res.normal = float4(normalize(normal), roughness);
	res.baseColor = float4(sqrt(saturate(albedo)), metallic);
	return res;
}

float WetHash21(float2 p)
{
	p = frac(p * float2(123.34, 456.21));
	p += dot(p, p + 45.32);
	return frac(p.x * p.y);
}

float WetValueNoise(float2 p)
{
	float2 i = floor(p);
	float2 f = frac(p);
	f = f * f * (3.0 - 2.0 * f);
	float a = WetHash21(i);
	float b = WetHash21(i + float2(1.0, 0.0));
	float c = WetHash21(i + float2(0.0, 1.0));
	float d = WetHash21(i + float2(1.0, 1.0));
	return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// Animated procedural raindrop concentric ripples on wet horizontal surfaces (R3/R4 dynamic wet surfaces)
float2 WetRainRipples(float2 worldXZ, float time, float rainDensity)
{
	float2 grad = float2(0.0, 0.0);
	float2 p = worldXZ * 1.65;
	float2 cell = floor(p);
	float2 f = frac(p) - 0.5;
	[unroll]
	for (int dy = -1; dy <= 1; ++dy)
	[unroll]
	for (int dx = -1; dx <= 1; ++dx)
	{
		float2 c = cell + float2(float(dx), float(dy));
		float h = WetHash21(c);
		float2 center = float2(dx, dy) + (float2(WetHash21(c + 17.3), WetHash21(c + 31.7)) - 0.5) * 0.7;
		float2 d = f - center;
		float dist = length(d);
		float phase = frac(time * (0.85 + 0.45 * h) + h * 7.0);
		float radius = phase * 0.55;
		float ring = dist - radius;
		float env = exp(-ring * ring * 180.0) * (1.0 - phase) * (1.0 - phase) * smoothstep(0.65, 0.05, dist);
		float wave = sin(ring * 42.0) * env;
		grad += (d / max(dist, 1e-3)) * wave;
	}
	return grad * rainDensity * 0.22;
}

void ApplyDynamicWetSurface(
	inout float3 albedo,
	inout float3 N,
	inout float roughness,
	float3 worldPos,
	float skyUp,
	bool foliage,
	bool hud)
{
	if (wet_params.x <= 0.001 || foliage || hud)
		return;
	float outdoorMask = smoothstep(0.14, 0.46, skyUp);
	if (outdoorMask <= 0.001)
		return;
	float camDist = length(worldPos - eye_position);
	float distFade = 1.0 - smoothstep(wet_params.z, wet_params.w, camDist);
	if (distFade <= 0.001)
		return;

	float wetness = wet_params.x * outdoorMask * distFade;
	float upFactor = smoothstep(0.42, 0.86, N.y);

	// Low-frequency world-space puddle variation on upward faces
	float pNoise = WetValueNoise(worldPos.xz * 0.22) * 0.65 + WetValueNoise(worldPos.xz * 0.65) * 0.35;
	float puddle = smoothstep(0.32, 0.72, pNoise + wetness * 0.35) * upFactor * wetness;

	// Vertical wall water-streak wetness
	float streakNoise = WetValueNoise(float2((worldPos.x + worldPos.z) * 2.5, worldPos.y * 0.65 + timers.x * 0.45 * wet_params.y));
	float wallWet = (1.0 - upFactor) * wetness * (0.45 + 0.55 * streakNoise) * smoothstep(-0.25, 0.15, N.y);

	float totalWet = saturate(max(wetness * upFactor * 0.85, max(puddle, wallWet)));
	// Porous surfaces darken when soaked (classic physically-based wetness)
	albedo *= lerp(1.0, 0.54, totalWet * saturate(roughness * 1.15));
	// Glossy water film on puddles and wet surfaces
	float targetRough = lerp(0.18, 0.05, puddle);
	roughness = lerp(roughness, min(roughness, targetRough), saturate(totalWet * 0.85 + puddle * 0.5));

	if (puddle > 0.08 && wet_params.y > 0.02 && camDist < wet_params.w * 0.85)
	{
		float rippleFade = (1.0 - smoothstep(wet_params.z * 0.5, wet_params.w * 0.85, camDist)) * puddle;
		float2 rip = WetRainRipples(worldPos.xz, timers.x, wet_params.y) * rippleFade;
		float3 flatUp = normalize(float3(rip.x, 1.0, rip.y));
		N = normalize(lerp(N, flatUp, saturate(puddle * 0.75)));
	}
}

float3 shade_pbr(
	float3 albedo,
	float3 N,
	float3 worldPos,
	float metallic,
	float roughness,
	float ao,
	float4 svPosition,
	float sunVis,
	uint shadingClass = SHADING_CLASS_STANDARD,
	float transmission = 0.0,
	bool includeAmbient = true,
	float sunThickness = 0.0,
	float3 skyNormal = float3(0.0, 0.0, 0.0),
	float bakedSkyVisibility = -1.0,
	bool hudReceiver = false,
	uint hybridSkipMask = 0u)
{
	float3 V = normalize(eye_position - worldPos);
	float3 L = normalize(-L_sun_dir_w);
	bool foliage = shadingClass == SHADING_CLASS_FOLIAGE;
	bool skipDirect = (hybridSkipMask & 1u) != 0u;
	bool skipAmbient = !includeAmbient || ((hybridSkipMask & 2u) != 0u);
	bool skipSpecIBL = (hybridSkipMask & 4u) != 0u;

	float2 sun = float2(sunVis, sunThickness);
	if (!skipDirect && sunVis < 0.0)
		sun = SunShadow(worldPos, svPosition, hudReceiver);

	float3 ambientColor = L_ambient.rgb + L_hemi_color.rgb * L_hemi_color.w;
	SkyProbeVisibility skyVisibility;
	if (bakedSkyVisibility >= 0.0)
		skyVisibility = SkyVisibilityUniform(bakedSkyVisibility);
	else
		skyVisibility = SkyProbeSample(worldPos, dot(skyNormal, skyNormal) > 0.25 ? skyNormal : N, V);

	ApplyDynamicWetSurface(albedo, N, roughness, worldPos,
		SkyProbeVisibilityToward(skyVisibility, float3(0.0, 1.0, 0.0)), foliage, hudReceiver);

	float3 sssColor = foliage ? albedo * foliage_sss.rgb * transmission * (1.0 - F_Schlick(saturate(dot(N, V)), DIELECTRIC_F0)) : 0.0;
	float3 finalColor = 0.0;
	if (foliage)
	{
		if (!skipDirect)
		{
			float sunTransmit = sun.x + (1.0 - sun.x) * FoliageTransmittance(sun.y, foliage_sss.w);
			finalColor += PBRDirectLighting(albedo, N, V, L, L_sun_color, 0.0, roughness, 1u) * sun.x
				+ FoliageTransmission(N, V, L, foliage_params2.x) * sunTransmit * sssColor * L_sun_color;
		}
		if (!skipAmbient)
		{
			float3 ambient = SkyLightingEnabled()
				? SkyAmbient(albedo, N, V, 0.0, roughness, ao, skyVisibility)
					+ PBRAmbient(albedo, N, V, 0.0, roughness, ao, L_ambient.rgb)
					+ albedo * (SkyIrradiance(-N) * SkyProbeVisibilityToward(skyVisibility, -N) + L_ambient.rgb) * ao * foliage_sss.rgb
						* (transmission * foliage_params.w)
				: PBRAmbient(albedo, N, V, 0.0, roughness, ao, ambientColor)
					+ albedo * ambientColor * ao * foliage_sss.rgb * (transmission * foliage_params.w);
			finalColor += ambient;
		}
	}
	else
	{
		if (!skipDirect)
		{
			finalColor += PBRDirectLighting(
				albedo, N, V, L,
				L_sun_color,
				metallic, roughness, (uint)pbr_diffuse_mode
			) * sun.x;
		}
		if (!skipAmbient)
		{
			// When RT handles specular reflections, suppress raster specular IBL while keeping diffuse ambient.
			float ambMetallic = skipSpecIBL ? 0.0 : metallic;
			float ambRoughness = skipSpecIBL ? 1.0 : roughness;
			float3 ambAlbedo = skipSpecIBL ? albedo * (1.0 - metallic) : albedo;
			float3 ambient = SkyLightingEnabled()
				? SkyAmbient(ambAlbedo, N, V, ambMetallic, ambRoughness, ao, skyVisibility)
					+ PBRAmbient(ambAlbedo, N, V, ambMetallic, ambRoughness, ao, L_ambient.rgb)
				: PBRAmbient(ambAlbedo, N, V, ambMetallic, ambRoughness, ao, ambientColor);
			finalColor += ambient;
		}
	}

#ifdef CLUSTERED_LIGHTING_FORWARD
	if (!skipDirect && svPosition.w != 0)
	{
		float linearDepth = mul(m_V, float4(worldPos, 1.0)).z;
		finalColor += EvaluateClusteredLights(
			worldPos, N, V, albedo, metallic, roughness,
			svPosition.xy, linearDepth, hudReceiver, (uint)pbr_diffuse_mode, shadingClass, sssColor);
	}
#endif

	return finalColor;
}

f_forward output_forward_pbr(
	float3 albedo,
	float3 worldNormal,
	float3 worldPos,
	float metallic,
	float roughness,
	float ao,
	float4 svPosition = float4(0, 0, 0, 0),
	float sunVis = -1.0,
	bool forwardOnly = false,
	float skyVisibility = -1.0)
{
	f_forward res;
	float3 N = normalize(worldNormal);
	res.normal = float4(N, roughness);
	res.baseColor = float4(sqrt(saturate(albedo)), metallic);
	if (!forwardOnly)
	{
		res.color = float4(0, 0, 0, ao);
		return res;
	}
	res.color = float4(shade_pbr(albedo, N, worldPos, metallic, roughness, ao, svPosition, sunVis, SHADING_CLASS_STANDARD, 0.0, true, 0.0, float3(0.0, 0.0, 0.0), skyVisibility), 1.0);
	return res;
}

f_forward output_gbuffer(float3 albedo, float3 worldNormal, float metallic, float roughness, float ao)
{
	f_forward res;
	res.color = float4(0, 0, 0, ao);
	res.normal = float4(normalize(worldNormal), roughness);
	res.baseColor = float4(sqrt(saturate(albedo)), metallic);
	return res;
}

#ifdef GBUFFER_OPTIMIZATION
gbuffer_data gbuffer_load_data( float2 tc : TEXCOORD, float2 pos2d, int iSample )
{
	gbuffer_data gbd;

	gbd.P = float3(0,0,0);
	gbd.hemi = 0;
	gbd.mtl = 0;
	gbd.C = 0;
	gbd.N = float3(0,0,0);

#ifndef USE_MSAA
	float4 P	= s_position.Sample( smp_nofilter, tc );
#else
	float4 P	= s_position.Load( int3( pos2d, 0 ), iSample );
#endif

	gbd.P  = float3( P.z * ( pos2d * pos_decompression_params.zw - pos_decompression_params.xy ), P.z );

	gbd.N = gbuf_unpack_normal( P.xy );

	gbd.mtl	= gbuf_unpack_mtl( P.w );

   gbd.hemi = gbuf_unpack_hemi( P.w );

#ifndef USE_MSAA
   float4	C	= s_diffuse.Sample( smp_nofilter, tc );
#else
   float4	C	= s_diffuse.Load( int3( pos2d, 0 ), iSample );
#endif

	gbd.C		= C.xyz;
	gbd.gloss	= C.w;

	return gbd;
}

gbuffer_data gbuffer_load_data( float2 tc : TEXCOORD, float2 pos2d )
{
   return gbuffer_load_data( tc, pos2d, 0 );
}

gbuffer_data gbuffer_load_data_offset( float2 tc : TEXCOORD, float2 OffsetTC : TEXCOORD, float2 pos2d )
{
	float2  delta	  = ( ( OffsetTC - tc ) * pos_decompression_params2.xy );

	return gbuffer_load_data( OffsetTC, pos2d + delta, 0 );
}

gbuffer_data gbuffer_load_data_offset( float2 tc : TEXCOORD, float2 OffsetTC : TEXCOORD, float2 pos2d, uint iSample )
{
   float2  delta	  = ( ( OffsetTC - tc ) * pos_decompression_params2.xy );

   return gbuffer_load_data( OffsetTC, pos2d + delta, iSample );
}

#else
gbuffer_data gbuffer_load_data( float2 tc : TEXCOORD, uint iSample )
{
	gbuffer_data gbd;

#ifndef USE_MSAA
	float4 P	= s_position.Sample( smp_nofilter, tc );
#else
   float4 P	= s_position.Load( int3( tc * pos_decompression_params2.xy, 0 ), iSample );
#endif

	gbd.P		= P.xyz;
	gbd.mtl		= P.w;

#ifndef USE_MSAA
	float4 N	= s_normal.Sample( smp_nofilter, tc );
#else
	float4 N	= s_normal.Load( int3( tc * pos_decompression_params2.xy, 0 ), iSample );
#endif

	gbd.N		= N.xyz;
	gbd.hemi	= N.w;

#ifndef USE_MSAA
	float4	C	= s_diffuse.Sample(  smp_nofilter, tc );
#else
	float4	C	= s_diffuse.Load( int3( tc * pos_decompression_params2.xy, 0 ), iSample );
#endif


	gbd.C		= C.xyz;
	gbd.gloss	= C.w;

	return gbd;
}

gbuffer_data gbuffer_load_data( float2 tc : TEXCOORD  )
{
   return gbuffer_load_data( tc, 0 );
}

gbuffer_data gbuffer_load_data_offset( float2 tc : TEXCOORD, float2 OffsetTC : TEXCOORD, uint iSample )
{
   return gbuffer_load_data( OffsetTC, iSample );
}

#endif

#if ( defined( MSAA_ALPHATEST_DX10_1_ATOC ) || defined( MSAA_ALPHATEST_DX10_1 ) )

#if MSAA_SAMPLES == 2
uint alpha_to_coverage ( float alpha, float2 pos2d )
{
	uint mask;
	uint pos = uint(pos2d.x) | uint( pos2d.y);
	if( alpha < 0.3333 )
		mask = 0;
	else if( alpha < 0.6666 )
		mask = 1 << ( pos & 1 );
	else 
		mask = 3;

	return mask;
}
#endif

#if MSAA_SAMPLES == 4
uint alpha_to_coverage ( float alpha, float2 pos2d )
{
	uint mask;

	float off = float( ( uint(pos2d.x) | uint( pos2d.y) ) & 3 );
	alpha = saturate( alpha - off * ( ( 0.2 / 4.0 ) / 3.0 ) );
	if( alpha < 0.40 )
	{
		if( alpha < 0.20 )
			mask = 0;	
		else if( alpha < 0.40 )
			mask = 1;
	}
  else
  {
	if( alpha < 0.60 )
	{
		mask = 3;
	}
	else if( alpha < 0.8 )
	  mask = 7;
	else
	  mask = 0xf;
 }

	return mask;
}
#endif

#if MSAA_SAMPLES == 8
uint alpha_to_coverage ( float alpha, float2 pos2d )
{
	uint mask;

	float off = float( ( uint(pos2d.x) | uint( pos2d.y) ) & 3 );
	alpha = saturate( alpha - off * ( ( 0.1111 / 8.0 ) / 3.0 ) );
  if( alpha < 0.4444 )
  {
	if( alpha < 0.2222 )
	{
		if( alpha < 0.1111 )
			mask = 0;	
		else
			mask = 1;
	}
	else 
	{
		if( alpha < 0.3333 )
		{  
			mask = 3;
		}
	    else
		{
			mask = 0x7;
		}
	}
  }
  else
  {
	  if( alpha < 0.6666 )
	  {
		if( alpha < 0.5555 )
		{
			mask = 0xf;
		}
		else
		{
			mask = 0x1F;
		}
	  }
	  else
	  {
		if( alpha < 0.7777 )
		{
			mask = 0x3F;
		}
		else if( alpha < 0.8888 )
		{
			mask = 0x7F;
		}
		else
			mask = 0xFF;
	 }
  }

	return mask;
}
#endif
#endif



#endif
