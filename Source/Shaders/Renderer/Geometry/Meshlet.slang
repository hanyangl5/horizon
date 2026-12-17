#pragma once

#include "../Common/SceneData.slang"

// The packed buffer contains headers, bounds, global uint vertex indices and byte triangle indices.
struct Meshlet
{
    uint VertexOffset;
    uint TriangleOffset;
    uint VertexCount;
    uint TriangleCount;
};

struct MeshletBounds
{
    float3 Center;
    float Radius;
    float3 ConeApex;
    float3 ConeAxis;
    float ConeCutoff;
};

uint FetchMeshletVertex(GpuDrawData Draw, uint Index, uint VertexId)
{
    ByteAddressBuffer Data = ResourceDescriptorHeap[NonUniformResourceIndex(Draw.MeshletSrv)];
    const Meshlet Header = Data.Load<Meshlet>(Index * sizeof(Meshlet));
    const uint Address = Header.TriangleOffset + VertexId;
    const uint Vertex = (Data.Load(Address & ~3u) >> ((Address & 3u) * 8u)) & 0xffu;
    return Data.Load(Header.VertexOffset + Vertex * sizeof(uint));
}
