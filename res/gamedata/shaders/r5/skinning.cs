// DX12: bends a model by its bones and puts it into the world, the same as skin.h does for the picture.
#define ROOT "RootConstants(num32BitConstants=3, b0), SRV(t0), SRV(t1), UAV(u0)"

cbuffer params : register(b0)
{
	uint	vertex_count;
	uint	first_bone;
	uint	first_vertex;	// where the bent ones go
};

struct vertex	// CRayTracer::SVertex
{
	float3	position;
	uint	bones;		// four numbers of a byte
	uint	weights;	// of the first three bones, the last one takes what is left
};
StructuredBuffer<vertex>	vertices	: register(t0);
StructuredBuffer<float4>	bones		: register(t1);	// three rows for every bone, from the model to the world
RWStructuredBuffer<float3>	bent		: register(u0);

[RootSignature(ROOT)]
[numthreads(64, 1, 1)]
void main(uint id : SV_DispatchThreadID)
{
	if (id >= vertex_count)
		return;
	const vertex v	= vertices[id];

	float rest = 1;
	float3 p = 0;
	for (uint i = 0; i < 4; ++i)
	{
		const float weight	= i < 3 ? ((v.weights >> i * 8) & 0xff) / 255.0 : rest;
		const uint bone		= first_bone + ((v.bones >> i * 8) & 0xff) * 3;
		const float4 from	= float4(v.position, 1);
		rest	-= weight;
		p		+= weight * float3(dot(bones[bone], from), dot(bones[bone + 1], from), dot(bones[bone + 2], from));
	}
	bent[first_vertex + id]	= p;
}
