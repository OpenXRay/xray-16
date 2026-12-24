// DX12: a corner of the triangle that covers all the window.
#include "r5\screen.h"

[RootSignature(ROOT)]
float4 main(uint number : SV_VertexID) : SV_Position
{
	return float4(float2(number & 1, number >> 1) * float2(4, -4) + float2(-1, 1), 0, 1);
}
