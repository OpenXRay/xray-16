// How light becomes colours of the picture, the same for all that is drawn into it.
static const float	WHITE	= 1.7 * 1.7;	// fWhiteIntensitySQR of tonemap() in common_functions.h
// around here and below the shades lie farther apart than the light does, as on film: the dark is not grey
static const float	DARK	= 0.06;

float3 get_pressed(float3 light)	// under white, as tonemap() does it
{
	const float grey	= dot(light, 0.3333);
	light	*= grey * (1 + DARK) / (grey + DARK);
	return light * (1 + light / WHITE) / (1 + light);
}

float3 get_unpressed(float3 color)	// and back
{
	const float3 light	= WHITE * 0.5 * (sqrt((1 - color) * (1 - color) + 4 * color / WHITE) - (1 - color));
	const float grey	= dot(light, 0.3333) / (1 + DARK);
	return light * (0.5 * (grey + sqrt(grey * grey + 4 * grey * DARK)) / max(grey * (1 + DARK), 0.000001));
}

// The share of what is seen in water, by the cosine of the angle to its normal: the flatter one looks, the more it
// reflects.
float get_reflected(float cosine)
{
	return pow(0.04 + 0.96 * pow(1 - saturate(cosine), 5), 1 / 2.2);
}
