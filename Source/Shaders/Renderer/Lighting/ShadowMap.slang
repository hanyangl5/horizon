// Adapted from Cookbook shadow.frag.slang; see ../../../../Examples/Renderer/Cookbook-LICENSE.txt.
#include "../Geometry/Geometry.slang"
void PSShadow(PSInput Input)
{
    ByteAddressBuffer Materials = ResourceDescriptorHeap[MaterialsSrv];
    GpuMaterialData   Material = Materials.Load<GpuMaterialData>(Input.MaterialData.x * sizeof(GpuMaterialData));
    if (Material.AlphaMode == RenderCategory::Masked)
    {
        float Alpha = Material.BaseColorFactor.a;
        if (Material.BaseColorTexture != INVALID_TEXTURE)
        {
            Texture2D<float4> Base = ResourceDescriptorHeap[NonUniformResourceIndex(Material.BaseColorTexture)];
            SamplerState      AlphaMaskSampler = SamplerDescriptorHeap[MaterialSampler];
            Alpha *= Base.Sample(AlphaMaskSampler, Input.Uv).a;
        }
        clip(Alpha - Material.AlphaCutoff);
    }
}
