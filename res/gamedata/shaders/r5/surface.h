// What a surface is made of and how it answers to light: for all that lights the pixels of the frame.

// The artists of the game have told cloth, stone, wood, leaves, weapons and metal apart, by the material of every
// texture in textures.ltx. These are the last numbers of each as the picture packs them.
// skin goes with the stone, earth with the wood, cars with the paint
static const uint	CLOTH = 4, STONE = 7, WOOD = 10, TILE = 12, LEAVES = 13, PAINT = 16, WEAPON = 21, METAL = 30,
	POLISHED = 31;

struct stuff
{
	float3	color;		// of the light that goes back to all sides, as it stands in the picture
	float3	front;		// share of the light that is mirrored from the front, as brightness
	float	rough;		// 0 is a mirror, on 1 nothing is seen but the light
	float	falloff;	// how soon it gets darker aside from the light
	uint	kind;
};

// color: the gloss is in w
stuff get_stuff(uint kind, float4 color)
{
	float2 rough	= kind <= CLOTH ? float2(1, 0.7) : kind <= STONE ? float2(0.95, 0.45) : kind <= WOOD ?
		float2(0.95, 0.5) : kind <= TILE ? float2(0.6, 0.2)
		: kind <= LEAVES ? float2(0.8, 0.45) : kind <= PAINT ? float2(0.7, 0.2) : kind <= WEAPON ? float2(0.5, 0.2) :
		kind <= METAL ? float2(0.7, 0.2) : float2(0.7, 0.05);
	const float high	= max(color.r, max(color.g, color.b));
	const float low		= min(color.r, min(color.g, color.b));
	// the lens of a sight or of binoculars lies on the texture of the whole thing: nothing else there is dark and
	// shines so much
	const float lens	= kind > PAINT && kind <= WEAPON ?
		smoothstep(0.25, 0.4, color.a) * (1 - smoothstep(0.35, 0.6, high)) : 0;
	// whatever the material of the texture is: only glass and glaze shine so much, the screen of a television, a
	// bottle, a sink
	const float glass	= kind <= LEAVES ? smoothstep(0.35, 0.55, color.a) : lens;
	// bare metal is grey: what has a colour on it is paint, rust or wood
	const float bare	= kind > LEAVES && kind <= METAL ?
		(1 - smoothstep(0.1, 0.4, (high - low) / max(high, 0.02))) * (1 - lens) : 0;
	// the artists have given iron hardly any gloss, only rust and dirt are so dull: where it is bare it shines, the
	// more the brighter it has been worn
	if (kind > WEAPON && kind <= METAL)
		rough.x	= lerp(rough.x, lerp(0.6, 0.42, smoothstep(0.1, 0.45, high)), bare);
	stuff s;
	s.color		= color.rgb * lerp(1, 0.7, bare) * lerp(1, 0.4, lens);
	// a glaze gets more than it has: the lamps are not as bright here as real ones are
	s.front		= lerp(lerp(0.04, 0.12, kind == POLISHED ? 1 : glass), min(color.rgb * color.rgb * 2 + 0.06, 0.9),
		bare);
	s.rough		= lerp(lerp(rough.x, rough.y, saturate(color.a * 3)), 0.05, glass);
	s.falloff	= kind <= CLOTH ? 0.75 : kind <= STONE ? 0.8 : kind <= LEAVES ? 0.9 : 1;
	s.kind		= kind;
	return s;
}

// How much of a wet surface has water standing on it, that mirrors: earth, stone and cloth soak it up, from leaves it
// runs down, on iron, paint and tiles it stays.
float get_film(uint kind, float gloss, float wet)
{
	return wet * (kind == LEAVES ? 0.08 : kind <= WOOD ? lerp(0.2, 1, saturate(gloss * 4)) : 1);
}

// Bumps that are smaller than a pixel make a surface rougher, else they would glitter. The other two are the normals
// beside this one.
float get_rough(stuff s, float3 normal, float3 beside, float3 below)
{
	const float unlike	= dot(beside - normal, beside - normal) + dot(below - normal, below - normal);
	return pow(saturate(pow(s.rough, 4) + min(unlike * 0.25, 0.2)), 0.25);
}

// How much of a light is mirrored to the eye: from what is smooth a small bright spot, from what is rough a wide pale
// one (GGX). It is for a surface that mirrors all, times front it is right. wide: tangent of half the angle that the
// light itself takes.
float get_shine(stuff s, float3 normal, float3 look, float3 side, float wide)
{
	// the spot of a mirror would be all grain, there the rays show the lamp itself
	static const float	SHARPEST	= 0.25;
	const float along	= saturate(dot(normal, side));
	if (along <= 0)
		return 0;
	const float seen	= saturate(dot(normal, -look)) + 0.01;
	const float3 middle	= normalize(side - look);
	const float sharp	= pow(max(s.rough, SHARPEST), 2);
	const float a		= min(sharp + wide * 0.5, 1);
	const float near	= saturate(dot(normal, middle));
	const float spot	= near * near * (a * a - 1) + 1;
	const float front	= dot(s.front, 0.3333);
	// Fresnel: aslant all mirrors, what is rough the least
	const float edge	= 1 + (max(1 - s.rough, front) / front - 1) * pow(1 - saturate(dot(middle, side)), 5);
	return along * min(sharp * sharp / (spot * spot) * 0.5 / lerp(2 * along * seen, along + seen, a) * edge, 60);
}

// And how much of all that lies around it, by the cosine of the angle that one looks at it under: Karis, "Physically
// Based Shading on Mobile".
float3 get_reflected(stuff s, float cosine)
{
	const float4 r	= s.rough * float4(-1, -0.0275, -0.572, 0.022) + float4(1, 0.0425, 1.04, -0.04);
	const float a	= min(r.x * r.x, exp2(-9.28 * saturate(cosine))) * r.x + r.y;
	return saturate(s.front * (-1.04 * a + r.z) + 1.04 * a + r.w);
}

// gbuf_unpack_normal in common_functions.h, as the eye sees it
float3 unpack_normal(float2 both)
{
	float3 normal;
	normal.z	= both.x;
	normal.x	= 2 * abs(both.y) - 1;
	normal.y	= (both.y < 0 ? -1 : 1) * sqrt(abs(1 - normal.x * normal.x - normal.z * normal.z));
	return normal;
}

// gbuf_unpack_hemi and gbuf_unpack_mtl in common_functions.h
void unpack(float both, out float hemi, out uint kind)
{
	const uint bits	= asuint(both);
	hemi		= ((bits >> 13) & 255) / 254.8;
	kind		= ((bits >> 21) & 15) + (bits & 0x80000000 ? 16 : 0);
}
