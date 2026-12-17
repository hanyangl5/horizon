/* Copyright (c) 2026 Horizon */
#pragma once

#include "Core/IFileSystem.h"
#include "Core/ILog.h"
#include "Core/ISpan.h"
#include "RHI/IGraphics.h"
#include "Graphics/RayTracing.h"

#include <stdint.h>

namespace hz
{
constexpr uint32_t MAX_SHADER_STAGES = 6;
constexpr uint32_t MAX_RENDER_TARGETS = MAX_RENDER_TARGET_ATTACHMENTS;

class CommandList;
class RenderContext;
class GPUBuffer;
class GPUTexture;
class GPUSampler;
class GPUShader;
class GPUPipeline;
struct SceneResourceAccess;

struct BufferDesc
{
    uint64_t            Size = 0;
    uint32_t            ElementCount = 0;
    uint32_t            StructStride = 0;
    const char*         Name = nullptr;
    const void*         pInitialData = nullptr;
    uint64_t            initialDataSize = 0;
    ResourceMemoryUsage usage = RESOURCE_MEMORY_USAGE_UNKNOWN;
    ResourceState       StartState = RESOURCE_STATE_UNDEFINED;
    DescriptorType      Descriptors = DESCRIPTOR_TYPE_UNDEFINED;
    BufferCreationFlags Flags = BUFFER_CREATION_FLAG_NONE;
};

struct TextureDesc
{
    uint32_t             Width = 0;
    uint32_t             Height = 0;
    uint32_t             Depth = 1;
    uint32_t             ArraySize = 1;
    uint32_t             MipLevels = 1;
    SampleCount          SampleCount = SAMPLE_COUNT_1;
    hz::Format           Format = hz::Format::UNDEFINED;
    ResourceState        StartState = RESOURCE_STATE_UNDEFINED;
    DescriptorType       Descriptors = DESCRIPTOR_TYPE_UNDEFINED;
    TextureCreationFlags Flags = TEXTURE_CREATION_FLAG_NONE;
    bool                 GetRenderTarget = false;
    const char*          Name = nullptr;
};

struct SamplerDesc
{
    FilterType  MinFilter = FILTER_LINEAR;
    FilterType  MagFilter = FILTER_LINEAR;
    MipMapMode  MipMapMode = MIPMAP_MODE_LINEAR;
    AddressMode AddressU = ADDRESS_MODE_REPEAT;
    AddressMode AddressV = ADDRESS_MODE_REPEAT;
    AddressMode AddressW = ADDRESS_MODE_REPEAT;
    float       MipLodBias = 0.0f;
    bool        SetLodRange = false;
    float       MinLod = 0.0f;
    float       MaxLod = 0.0f;
    float       MaxAnisotropy = 0.0f;
    CompareMode CompareFunc = CMP_NEVER;
};

struct ShaderStageDesc
{
    ShaderStage stage = SHADER_STAGE_NONE;
    const void* pSource = nullptr;
    uint32_t    sourceSize = 0;
    const char* pEntryPoint = "main";
    const char* Name = nullptr;
};

enum class ShaderLanguage
{
    Auto,
    HLSL,
    Slang,
    DXIL,
};

struct ShaderDesc
{
    hz::Span<ShaderStageDesc> stages = {};
    ResourceDirectory         sourceDirectory = DirectoryShaderSources;
    const char*               pFileName = nullptr;
    ShaderLanguage            language = ShaderLanguage::Auto;
};

struct ColorTargetDesc
{
    Format        Format = Format::UNDEFINED;
    BlendConstant srcFactor = BC_ONE;
    BlendConstant dstFactor = BC_ZERO;
    BlendConstant srcAlphaFactor = BC_ONE;
    BlendConstant dstAlphaFactor = BC_ZERO;
    BlendMode     blendMode = BM_ADD;
    BlendMode     blendAlphaMode = BM_ADD;
    ColorMask     colorWriteMask = COLOR_MASK_ALL;
};

struct GraphicsPipelineDesc
{
    ShaderDesc            shaderDesc = {};
    VertexLayout          vertexLayout = {};
    RasterizerStateDesc   rasterizer = { .cullMode = CULL_MODE_NONE, .fillMode = FILL_MODE_SOLID, .frontFace = FRONT_FACE_CCW };
    DepthStateDesc        Depth = { .depthTest = false, .depthWrite = false, .depthFunc = CMP_ALWAYS };
    Span<ColorTargetDesc> colorTargets = {};
    bool                  alphaToCoverage = false;
    hz::Format            depthStencilFormat = hz::Format::UNDEFINED;
    PrimitiveTopology     topology = PRIMITIVE_TOPO_TRI_LIST;
    SampleCount           SampleCount = SAMPLE_COUNT_1;
    uint32_t              IndirectConstantCount = 0; // RootConstant0 values preceding each indirect DRAW.
    const char*           Name = nullptr;
};

struct ComputePipelineDesc
{
    ShaderDesc  shaderDesc = {};
    const char* Name = nullptr;
};

struct ColorAttachment
{
    const GPUTexture* pTexture;
    LoadActionType    loadAction;
    StoreActionType   storeAction;
    ClearValue        ClearValue;
};

struct DepthAttachment
{
    const GPUTexture* pTexture;
    LoadActionType    loadAction;
    StoreActionType   storeAction;
    ClearValue        ClearValue;
    bool              ReadOnly = false;
};

struct RenderPassDesc
{
    Span<ColorAttachment> colorAttachments = {};
    DepthAttachment       depthAttachment = {};
};

class GPUBuffer
{
public:
    GPUBuffer() = default;
    ~GPUBuffer();
    GPUBuffer(GPUBuffer&&) noexcept;
    GPUBuffer& operator=(GPUBuffer&&) noexcept;
    GPUBuffer(const GPUBuffer&) = delete;
    GPUBuffer&    operator=(const GPUBuffer&) = delete;
    bool          IsValid() const { return pBuffer != nullptr; }
    Buffer*       Get() const { return pBuffer; }
    uint64_t      GetSize() const { return Size; }
    uint32_t      GetSrvIndex() const { return getBufferSrvIndex(pBuffer); }
    uint32_t      GetUavIndex() const { return getBufferUavIndex(pBuffer); }
    ResourceState ShaderReadState() const;
    uint32_t      GetCbvIndex() const { return getBufferCbvIndex(pBuffer); }

private:
    GPUBuffer(RenderContext*, Buffer*, uint64_t, ResourceMemoryUsage, DescriptorType, ResourceState);
    void                  Destroy();
    RenderContext*        pContext = nullptr;
    Buffer*               pBuffer = nullptr;
    uint64_t              Size = 0;
    ResourceMemoryUsage   usage = RESOURCE_MEMORY_USAGE_UNKNOWN;
    DescriptorType        Descriptors = DESCRIPTOR_TYPE_UNDEFINED;
    mutable ResourceState state = RESOURCE_STATE_UNDEFINED;
    friend struct SceneResourceAccess;
    friend class CommandList;
    friend class RenderContext;
};

struct BufferSrv
{
    const GPUBuffer* Buffer = nullptr;
    uint32_t         Index = UINT32_MAX;
    bool             IsValid() const { return Buffer && Index != UINT32_MAX; }
};

class GPUTexture
{
public:
    GPUTexture() = default;
    ~GPUTexture();
    GPUTexture(GPUTexture&&) noexcept;
    GPUTexture& operator=(GPUTexture&&) noexcept;
    GPUTexture(const GPUTexture&) = delete;
    GPUTexture&   operator=(const GPUTexture&) = delete;
    bool          IsValid() const { return pTexture != nullptr; }
    Texture*      Get() const { return pTexture; }
    uint32_t      GetSrvIndex() const { return getTextureSrvIndex(pTexture); }
    uint32_t      GetUavIndex(uint32_t mip = 0) const { return getTextureUavIndex(pTexture, mip); }
    RenderTarget* GetRenderTarget() const { return pRenderTarget; }
    uint32_t      GetWidth() const;
    uint32_t      GetHeight() const;
    uint32_t      GetArraySize() const;
    bool          IsCube() const;
    uint32_t      GetMipLevels() const;
    Format        GetFormat() const;

private:
    GPUTexture(RenderContext*, Texture*, RenderTarget*, ResourceState, bool owned = true);
    void                  Destroy();
    RenderContext*        pContext = nullptr;
    Texture*              pTexture = nullptr;
    RenderTarget*         pRenderTarget = nullptr;
    mutable ResourceState state = RESOURCE_STATE_UNDEFINED;
    bool                  owned = false;
    friend struct SceneResourceAccess;
    friend class CommandList;
    friend class RenderContext;
};

class GPUSampler
{
public:
    GPUSampler() = default;
    ~GPUSampler();
    GPUSampler(GPUSampler&&) noexcept;
    GPUSampler& operator=(GPUSampler&&) noexcept;
    GPUSampler(const GPUSampler&) = delete;
    GPUSampler& operator=(const GPUSampler&) = delete;
    bool        IsValid() const { return pSampler != nullptr; }
    Sampler*    Get() const { return pSampler; }
    uint32_t    GetIndex() const { return getSamplerIndex(pSampler); }

private:
    GPUSampler(RenderContext*, Sampler*);
    void           Destroy();
    RenderContext* pContext = nullptr;
    Sampler*       pSampler = nullptr;
    friend class CommandList;
    friend class RenderContext;
};

class GPUShader
{
public:
    GPUShader() = default;
    ~GPUShader();
    GPUShader(GPUShader&&) noexcept;
    GPUShader& operator=(GPUShader&&) noexcept;
    GPUShader(const GPUShader&) = delete;
    GPUShader& operator=(const GPUShader&) = delete;
    bool       IsValid() const { return pShader != nullptr; }
    Shader*    Get() const { return pShader; }

private:
    GPUShader(RenderContext*, Shader*);
    void           Destroy();
    RenderContext* pContext = nullptr;
    Shader*        pShader = nullptr;
    friend class CommandList;
    friend class RenderContext;
};

class GPUPipeline
{
public:
    GPUPipeline() = default;
    ~GPUPipeline();
    GPUPipeline(GPUPipeline&&) noexcept;
    GPUPipeline& operator=(GPUPipeline&&) noexcept;
    GPUPipeline(const GPUPipeline&) = delete;
    GPUPipeline& operator=(const GPUPipeline&) = delete;
    bool         IsValid() const { return pPipeline != nullptr; }
    Pipeline*    Get() const { return pPipeline; }

private:
    GPUPipeline(RenderContext*, Pipeline*, RootSignature*, GPUShader&&, CommandSignature* = nullptr);
    void              Destroy();
    RenderContext*    pContext = nullptr;
    Pipeline*         pPipeline = nullptr;
    RootSignature*    pRootSignature = nullptr;
    CommandSignature* pDrawIndirectSignature = nullptr;
    GPUShader         shader;
    friend class CommandList;
    friend class RenderContext;
};
} // namespace hz
