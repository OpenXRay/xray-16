#pragma once

#include <nvrhi/nvrhi.h>
#include "Include/xrRender/EnvironmentRender.h"
#include "Layers/xrRender/ResourceManager/TextureManager.h"

class CEnvironment;

namespace xray::render::fg
{
class FGEnvDescriptorRender : public IEnvDescriptorRender
{
public:
    void OnDeviceCreate(CEnvDescriptor& owner) override;
    void OnDeviceDestroy() override;

    void Copy(IEnvDescriptorRender& _in) override;
};

bool ResolveSkyTextures(CEnvironment& environment, nvrhi::ITexture*& sky0, nvrhi::ITexture*& sky1);

class FGEnvironmentRender : public IEnvironmentRender
{
public:
    void Copy(IEnvironmentRender& _in) override;

    void RenderSky(CEnvironment& env) override {}

    void RenderClouds(CEnvironment& env) override {}

    void OnDeviceCreate() override;
    void OnDeviceDestroy() override;
    void Clear() override;
    void lerp(CEnvDescriptorMixer& currentEnv, IEnvDescriptorRender* inA, IEnvDescriptorRender* inB) override;
    const particles_systems::library_interface& particles_systems_library() override;

    void DrawSky(nvrhi::ICommandList* cmdList, nvrhi::IFramebuffer* framebuffer, CEnvironment* environment, u32 width, u32 height);
    void DrawSun(nvrhi::ICommandList* cmdList, nvrhi::IFramebuffer* framebuffer, CEnvironment* environment, u32 width, u32 height);
    nvrhi::ITexture* AcquireTexture(const shared_str& name);
    void InvalidateShadersAndPipelines();

private:
    void InitSkyResources();
    void InitCloudsResources(CEnvironment& environment);
    void DrawClouds(nvrhi::ICommandList* cmdList, nvrhi::IFramebuffer* framebuffer, CEnvironment* environment, u32 width, u32 height);
    void InitSunResources();

    nvrhi::IDevice* m_device = nullptr;
    nvrhi::BufferHandle m_skyVertexBuffer;
    nvrhi::BufferHandle m_skyIndexBuffer;
    nvrhi::BufferHandle m_skyConstantBuffer;
    nvrhi::TextureHandle m_skyPlaceholderCube;
    nvrhi::SamplerHandle m_skySampler;
    nvrhi::ShaderHandle m_skyVS;
    nvrhi::ShaderHandle m_skyPS;
    nvrhi::InputLayoutHandle m_skyInputLayout;
    nvrhi::BindingLayoutHandle m_skyBindingLayout;
    nvrhi::GraphicsPipelineHandle m_skyPipeline;
    bool m_skyInitialized = false;

    nvrhi::BufferHandle m_cloudsVertexBuffer;
    nvrhi::BufferHandle m_cloudsIndexBuffer;
    nvrhi::TextureHandle m_cloudsPlaceholderTex;
    nvrhi::ShaderHandle m_cloudsVS;
    nvrhi::ShaderHandle m_cloudsPS;
    nvrhi::InputLayoutHandle m_cloudsInputLayout;
    nvrhi::BindingLayoutHandle m_cloudsBindingLayout;
    nvrhi::GraphicsPipelineHandle m_cloudsPipeline;
    u32 m_cloudsIndexCount = 0;
    bool m_cloudsInitialized = false;
    bool m_cloudsFailed = false;

    nvrhi::BufferHandle m_sunVertexBuffer;
    nvrhi::BufferHandle m_sunIndexBuffer;
    nvrhi::TextureHandle m_sunPlaceholderTex;
    nvrhi::ShaderHandle m_sunVS;
    nvrhi::ShaderHandle m_sunPS;
    nvrhi::InputLayoutHandle m_sunInputLayout;
    nvrhi::BindingLayoutHandle m_sunBindingLayout;
    nvrhi::GraphicsPipelineHandle m_sunPipeline;
    bool m_sunInitialized = false;

    xr_map<shared_str, resources::TextureRef> m_textures;
};
}
