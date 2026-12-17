void ClipSelectionSurface(PSInput Input)
{
    ByteAddressBuffer Materials = ResourceDescriptorHeap[MaterialsSrv];
    GpuMaterialData Material = Materials.Load<GpuMaterialData>(Input.MaterialData.x * sizeof(GpuMaterialData));
    if (Material.AlphaMode == 1)
    {
        SamplerState SurfaceSampler = SamplerDescriptorHeap[MaterialSampler];
        float Alpha = Material.BaseColorFactor.a;
        if (Material.BaseColorTexture != INVALID_TEXTURE)
        {
            Texture2D<float4> BaseColor = ResourceDescriptorHeap[NonUniformResourceIndex(Material.BaseColorTexture)];
            Alpha *= BaseColor.Sample(SurfaceSampler, Input.Uv).a;
        }
        RunAlphaTest(Alpha, Material.AlphaCutoff / max(32.0 * fwidth(Input.Uv.x), 1.0), Input.Position.xy);
    }
}

RenderInstance GetPickInstance()
{
    StructuredBuffer<GpuDrawData> Draws = ResourceDescriptorHeap[DrawsSrv];
    ByteAddressBuffer Instances = ResourceDescriptorHeap[InstancesSrv];
    return Instances.Load<RenderInstance>(Draws[InstanceIndex].Instance * sizeof(RenderInstance));
}

PSInput MaskVS(uint VertexId : SV_VertexID)
{
    PSInput Output = VSIndirect(VertexId);
    Output.MaterialData.y = uint(all(GetPickInstance().Primitive == uint2(MaterialIndex, MaterialId)));
    return Output;
}

float MaskPS(PSInput Input) : SV_Target0
{
    ClipSelectionSurface(Input);
    return float(Input.MaterialData.y);
}

uint2 PickPS(PSInput Input) : SV_Target0
{
    ClipSelectionSurface(Input);
    return GetPickInstance().Id;
}
