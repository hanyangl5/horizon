#include "DrawCommands.slang"
#include "Meshlet.slang"
#include "../Common/Frame.slang"
#include "../Common/Material.slang"

cbuffer RootConstant0
{
    uint DrawsSrv;
    uint InstancesSrv;
    uint MaterialsSrv;
    uint FrameSrv;
    uint MeshletWorkSrv;
    uint DrawListsSrv;
    uint DrawCountsUav;
    uint DrawListCount;
};

bool OutsidePlane(float4 Plane, MeshletBounds Bounds)
{
    return dot(Plane, float4(Bounds.Center, 1)) < -Bounds.Radius * length(Plane.xyz);
}

bool MeshletVisible(MeshletBounds Bounds, float4x4 World, FrameData Frame, uint MaterialIndex)
{
    // Pull the six clip planes into object space. This keeps the sphere test conservative under scale and shear.
    const float4x4 Clip = mul(Frame.ViewProjection, World);
    if (OutsidePlane(Clip[3] + Clip[0], Bounds) || OutsidePlane(Clip[3] - Clip[0], Bounds) ||
        OutsidePlane(Clip[3] + Clip[1], Bounds) || OutsidePlane(Clip[3] - Clip[1], Bounds) ||
        OutsidePlane(Clip[2], Bounds) || OutsidePlane(Clip[3] - Clip[2], Bounds))
        return false;

    if (MaterialsSrv != INVALID_TEXTURE && Bounds.ConeCutoff < 1.0)
    {
        ByteAddressBuffer Materials = ResourceDescriptorHeap[MaterialsSrv];
        if (Materials.Load<GpuMaterialData>(MaterialIndex * sizeof(GpuMaterialData)).DoubleSided != 0)
            return true;

        const float3x3 Basis = transpose((float3x3)World);
        const float3 YZ = cross(Basis[1], Basis[2]);
        const float Det = dot(Basis[0], YZ);
        // Mirrored and singular transforms cannot use the original normal cone.
        if (Det > 1e-8)
        {
            const float3 Eye = Frame.Eye.xyz - mul(World, float4(0, 0, 0, 1)).xyz;
            const float3 LocalEye = float3(dot(Eye, YZ), dot(Eye, cross(Basis[2], Basis[0])),
                                           dot(Eye, cross(Basis[0], Basis[1]))) / Det;
            const float3 Ray = Bounds.ConeApex - LocalEye;
            if (dot(Ray, Bounds.ConeAxis) > Bounds.ConeCutoff * length(Ray))
                return false;
        }
    }
    return true;
}

[shader("compute")]
[numthreads(MESHLETS_PER_BATCH, 1, 1)]
void CSMain(uint Lane : SV_GroupIndex, uint3 Group : SV_GroupID)
{
    ByteAddressBuffer Work = ResourceDescriptorHeap[MeshletWorkSrv];
    StructuredBuffer<GpuDrawData> Draws = ResourceDescriptorHeap[DrawsSrv];
    StructuredBuffer<FrameData> Frames = ResourceDescriptorHeap[FrameSrv];
    ByteAddressBuffer Instances = ResourceDescriptorHeap[InstancesSrv];
    const uint BatchCount = Work.Load(BatchCountOffset);
    for (uint Batch = Group.x; Batch < BatchCount; Batch += MaxMeshletGroups)
    {
        const MeshletBatch Range = Work.Load<MeshletBatch>(MeshletBatchOffset(Batch));
        const GpuDrawData Draw = Draws[Range.DrawId];
        const uint Local = Range.FirstMeshlet + Lane;
        if (Local >= Draw.MeshletCount)
            continue;

        const uint Index = Draw.FirstMeshlet + Local;
        ByteAddressBuffer Data = ResourceDescriptorHeap[Draw.MeshletSrv];
        const MeshletBounds Bounds = Data.Load<MeshletBounds>(Draw.MeshletBoundsOffset + Index * sizeof(MeshletBounds));
        const float4x4 World = Instances.Load<RenderInstance>(Draw.Instance * sizeof(RenderInstance)).Current;
        if (!MeshletVisible(Bounds, World, Frames[0], Draw.Material))
            continue;

        const Meshlet Header = Data.Load<Meshlet>(Index * sizeof(Meshlet));
        const IndirectDrawCommand Command = { Range.DrawId, Index, Header.TriangleCount * 3, 1, 0, 0 };
        AppendDrawCommands(DrawListsSrv, DrawListCount, DrawCountsUav, Draw.Category, true, Command);
    }
}
