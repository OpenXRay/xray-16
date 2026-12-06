#include "common.h"

v2p_TL main(v_TL I)
{
	v2p_TL O;
	O.HPos = mul(m_VP, float4(I.P.xyz, 1.0));
	O.Tex0 = I.Tex0;
	O.Color = I.Color.bgra;
	O.TexIdx = I.TexIdx;
	return O;
}
