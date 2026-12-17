// Adapted from Cookbook Renderer/src/scene/Skybox.h; see ../Cookbook-LICENSE.txt.
#include "EnvironmentPass.h"

#include "Core/ILog.h"
#include "Core/IToolFileSystem.h"
#include <ThirdParty/tinyimageformat/tinyimageformat_query.h>

EnvironmentPass::EnvironmentPass(hz::RenderContext& Context, hz::Format ColorFormat, hz::Format DepthFormat): RenderPass(Context, "Skybox")
{
    Pipeline = Context.CreateGraphicsPipeline({
        .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSMain" },
                                    { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSMain" } },
                        .pFileName = "Lighting/Skybox.slang" },
        .Depth = { .depthTest = true, .depthWrite = false, .depthFunc = CMP_LEQUAL },
        .colorTargets = { { .Format = ColorFormat } },
        .depthStencilFormat = DepthFormat,
        .Name = "Renderer.Skybox",
    });
    Sampler = Context.CreateSampler(
        { .AddressU = ADDRESS_MODE_CLAMP_TO_EDGE, .AddressV = ADDRESS_MODE_CLAMP_TO_EDGE, .AddressW = ADDRESS_MODE_CLAMP_TO_EDGE });
    ASSERT(Pipeline.IsValid() && Sampler.IsValid());
}

bool EnvironmentPass::Load(const EnvironmentFiles& Files)
{
    const char* Paths[] = { Files.Prefiltered, Files.Irradiance, Files.BrdfLut };
    for (const char* Path : Paths)
    {
        if (!Path || !Path[0] || !FileExists(Files.Directory, Path))
        {
            LOGF(Error, "Environment requires prefiltered and irradiance cubemaps plus a BRDF LUT; missing '%s' in '%s'",
                 Path ? Path : "<unset>", GetResourceDirectory(Files.Directory));
            return false;
        }
    }
    hz::GPUTexture Candidate[3];
    for (uint32_t Index = 0; Index < 3; ++Index)
    {
        Candidate[Index] = Context.LoadTexture(Files.Directory, Paths[Index]);
        if (!Candidate[Index].IsValid())
        {
            return false;
        }
        const hz::GPUTexture& Texture = Candidate[Index];
        const bool            Cube = Index != 2;
        const TinyImageFormat Format = (TinyImageFormat)Texture.GetFormat();
        if (Texture.GetArraySize() != (Cube ? 6u : 1u) || (Cube && Texture.GetWidth() != Texture.GetHeight()) ||
            (Index == 0 && Texture.GetMipLevels() < 2) || !TinyImageFormat_IsFloat(Format) || TinyImageFormat_HasDepthOrStencil(Format) ||
            TinyImageFormat_IsSRGB(Format))
        {
            LOGF(Error, "Invalid environment texture '%s': expected linear floating-point %s%s", Paths[Index],
                 Cube ? "cubemap" : "2D BRDF LUT", Index == 0 ? " with prefiltered mip levels" : "");
            return false;
        }
    }
    PrefilteredMipCount = Candidate[0].GetMipLevels();
    Prefiltered = std::move(Candidate[0]);
    Irradiance = std::move(Candidate[1]);
    BrdfLut = std::move(Candidate[2]);
    return true;
}

bool EnvironmentPass::IsValid() const
{
    return Pipeline.IsValid() && Sampler.IsValid() && Prefiltered.IsValid() && Irradiance.IsValid() && BrdfLut.IsValid();
}

// Mirrors the RootConstant0 block of Skybox.slang field for field.
struct SkyboxConstants
{
    uint32_t FrameDataSrv;
    uint32_t EnvironmentSrv;
    uint32_t EnvironmentSampler;
    float    Intensity;
    Vector4  Tint;
    float2   Rotation;
};
static_assert(sizeof(SkyboxConstants) == 12 * sizeof(uint32_t));

void EnvironmentPass::AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out) const
{
    Out.Color = In.Color;
    hz::FrameGraphPass Pass = FG.AddPass(GetName());
    Pass.Modify(Out.Color, RESOURCE_STATE_RENDER_TARGET);
    Pass.Read(In.Depth, RESOURCE_STATE_DEPTH_READ);
    Pass.Read(In.Frame.Buffer);
    const hz::FrameGraphTexture Sky = Pass.Read(&In.Sky);
    Pass.Execute(
        [this, In, Sky](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            const hz::GPUTexture& Color = *Resources.GetTexture(In.Color);
            const SkyboxConstants Params = {
                .FrameDataSrv = In.Frame.Index,
                .EnvironmentSrv = Resources.GetSrv(Sky),
                .EnvironmentSampler = Sampler.GetIndex(),
                .Intensity = In.Intensity,
                .Tint = In.Tint,
                .Rotation = In.Rotation,
            };
            Cmd.SetPipeline(Pipeline);
            Cmd.BeginRendering(
                { .colorAttachments = { { .pTexture = &Color, .loadAction = LOAD_ACTION_LOAD, .storeAction = STORE_ACTION_STORE } },
                  .depthAttachment = { .pTexture = Resources.GetTexture(In.Depth),
                                       .loadAction = LOAD_ACTION_LOAD,
                                       .storeAction = STORE_ACTION_STORE,
                                       .ReadOnly = true } });
            Cmd.SetViewport(0, 0, float(Color.GetWidth()), float(Color.GetHeight()));
            Cmd.SetScissor(0, 0, Color.GetWidth(), Color.GetHeight());
            Cmd.SetRootConstants(Params);
            Cmd.Draw(36);
            Cmd.EndRendering();
        });
}
