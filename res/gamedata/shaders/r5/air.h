// The light in the air on the way of the eye: what all that work on it share.
static const float	AIR_RANGE	= 60;	// metres, what is farther away lies in the fog of the weather

// How unlike the light in the air is before two things that lie so far away; from 1 on they have nothing to do with
// each other. Most of it hangs near the eye: whether a leaf ends the look twenty metres away or the sky much later
// changes little, a wall beside the eye all.
float get_air_difference(float far, float other)
{
	return abs(exp(-far / 12) - exp(-other / 12)) * 9;
}
