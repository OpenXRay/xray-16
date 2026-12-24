// The light in the air before the eye: the view is cut into cells, the nearer the finer, and rays find out how much
// light comes into each of them. smoke_rays.cs fills them, particle.ps takes the light of the smoke from them.
static const uint2	SMOKE_CELLS		= uint2(64, 36);	// over the frame
static const uint	SMOKE_LAYERS	= 32;				// away from the eye
// of the layers, that lie side by side in one texture: CRayTracer::CreateTargets
static const uint	SMOKE_COLUMNS	= 8;
static const float	SMOKE_NEAR		= 0.3;
static const float	SMOKE_FAR		= 80;

float get_smoke_layer(float distance)	// along the view
{
	return log(max(distance, SMOKE_NEAR) / SMOKE_NEAR) / log(SMOKE_FAR / SMOKE_NEAR) * SMOKE_LAYERS;
}

float get_smoke_distance(float layer)
{
	return SMOKE_NEAR * pow(SMOKE_FAR / SMOKE_NEAR, layer / SMOKE_LAYERS);
}

float4 get_smoke_cell(Texture2D<float4> cells, SamplerState linear_any, float2 at, uint layer)
{
	return cells.SampleLevel(linear_any, (float2(layer % SMOKE_COLUMNS, layer / SMOKE_COLUMNS) * SMOKE_CELLS + at) /
		float2(SMOKE_CELLS * uint2(SMOKE_COLUMNS, SMOKE_LAYERS / SMOKE_COLUMNS)), 0);
}

float4 get_smoke(Texture2D<float4> cells, SamplerState linear_any, float2 place, float distance)
{
	const float2 at		= clamp(place * SMOKE_CELLS, 0.5, SMOKE_CELLS - 0.5);	// not into the layer beside it
	const float layer	= clamp(get_smoke_layer(distance) - 0.5, 0, SMOKE_LAYERS - 1.001);
	return lerp(get_smoke_cell(cells, linear_any, at, uint(layer)),
		get_smoke_cell(cells, linear_any, at, uint(layer) + 1), frac(layer));
}
