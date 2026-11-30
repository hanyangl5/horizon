cbuffer RootConstant0
{
    uint TextureIndex, SamplerIndex;
};

struct Vertex
{
    float4 Position : SV_Position;
    float2 UV : TEXCOORD0;
};

[shader("vertex")]
Vertex VSMain(uint Id : SV_VertexID)
{
    Vertex V;
    V.UV = float2((Id << 1) & 2, Id & 2);
    V.Position = float4(V.UV * float2(2, -2) + float2(-1, 1), 0, 1);
    return V;
}

[shader("fragment")]
float4 PSMain(Vertex V) : SV_Target0
{
    Texture2D<float4> Source = ResourceDescriptorHeap[TextureIndex];
    SamplerState Linear = SamplerDescriptorHeap[SamplerIndex];
    return Source.SampleLevel(Linear, V.UV, 0);
}
