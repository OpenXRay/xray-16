// What looks like chance and is the same every time.

// Interleaved gradient noise: neighbouring pixels get values far from each other, a small filter averages them well.
float get_noise(float2 pixel)
{
	return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

float get_hash(float2 cell)
{
	return frac(sin(dot(cell, float2(127.1, 311.7))) * 43758.5453);
}

float4 get_hash(uint4 number)
{
	return (((number ^ (number >> 16)) * 0x45d9f3b) >> 8) / 16777216.0;
}

float get_hills(float2 place)	// smooth, from 0 to 1
{
	const float2 cell	= floor(place);
	float2 part			= place - cell;
	part				= part * part * (3 - 2 * part);
	return lerp(lerp(get_hash(cell), get_hash(cell + float2(1, 0)), part.x),
		lerp(get_hash(cell + float2(0, 1)), get_hash(cell + float2(1, 1)), part.x), part.y);
}

// The same in space, and how steep it is there. The corners are whole numbers up to the end: two cells have to find the
// very same height in the corner that they share, or the hills would be cut along it.
float get_hills(float3 place, out float3 slope)
{
	static const uint3 APART	= uint3(73856093, 19349663, 83492791);
	const float3 cell	= floor(place);
	const float3 part	= place - cell;
	const float3 smooth	= part * part * (3 - 2 * part);
	const uint3 low		= uint3(int3(cell)) * APART;
	const uint3 high	= low + APART;
	const uint4 sides	= uint4(low.x, high.x, low.x, high.x) ^ uint4(low.y, low.y, high.y, high.y);
	const float4 below	= get_hash(sides ^ low.z);
	const float4 above	= get_hash(sides ^ high.z);
	const float4 here	= lerp(below, above, smooth.z);
	const float4 up		= above - below;
	const float2 rows	= lerp(here.xz, here.yw, smooth.x);
	slope	= 6 * part * (1 - part) * float3(lerp(here.y - here.x, here.w - here.z, smooth.y), rows.y - rows.x,
		lerp(lerp(up.x, up.y, smooth.x), lerp(up.z, up.w, smooth.x), smooth.y));
	return lerp(rows.x, rows.y, smooth.y);
}
