// The waves that the wind drives over the water, on top of how the game itself moves it: shared\watermove.h.
// water_wind in forward.h: where it blows to along x and z, how hard from 0 to 1, seconds.

// The water rises and falls with the wind, without one it hardly moves.
float4 move_water(float4 still)
{
	const float4 moved	= watermove(still);
	return float4(moved.x, lerp(still.y, moved.y, 0.2 + 3 * water_wind.z), moved.zw);
}

// The normal of the water in the world. Nt is that of the ripples in tangent space, place is x and z in the world.
// Without wind it is all but a mirror; the gusts run over it as patches, and the waves go with the wind, the long ones
// faster.
float3 calc_waves(float3 Nt, float3x3 to_world, float2 place)
{
	const float2 way	= water_wind.xy;
	const float2 aside	= float2(-way.y, way.x);
	const float seconds	= water_wind.w;
	const float gust	= sin(dot(place, way) * 0.13 - seconds * 0.9 +
		1.7 * sin(dot(place, aside) * 0.11 + seconds * 0.13));
	const float force	= water_wind.z * (1 + 0.5 * gust);

	Nt.xy	*= 0.12 + 1.3 * force;
	float3 N	= normalize(mul(to_world, Nt));

	// of deep water: length and speed belong together
	static const float4 waves[5]	= {		// how much aside, radians a metre, steepness, where it begins
		float4(0.10, 1.3, 0.055, 0.0), float4(-0.35, 2.3, 0.060, 1.9), float4(0.45, 3.9, 0.055, 4.1),
		float4(-0.15, 6.7, 0.050, 2.7), float4(0.70, 11.3, 0.040, 5.3)
	};
	float2 slope	= 0;
	for (int i = 0; i < 5; ++i)
	{
		const float2 to	= normalize(way + aside * waves[i].x);
		slope	+= to * waves[i].z * cos(dot(place, to) * waves[i].y - seconds * sqrt(9.8 * waves[i].y) + waves[i].w);
	}
	N.xz	-= slope * force * 1.6;
	return normalize(N);
}
