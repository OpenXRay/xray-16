#pragma once

// Plain C++ facade over MetalFX so frame graph passes stay out of Objective-C++.
#include <nvrhi/nvrhi.h>

namespace xray::render::mfx
{
enum class Feature
{
    TemporalScaler,
    DenoisedScaler,
    FrameInterpolator,
};

bool IsSupported(nvrhi::IDevice* device, Feature feature);
float MaxScale(nvrhi::IDevice* device);

struct TemporalScaler;
struct DenoisedScaler;
struct FrameInterpolator;

struct TemporalDesc
{
    nvrhi::Format color = nvrhi::Format::RGBA16_FLOAT;
    nvrhi::Format depth = nvrhi::Format::D32;
    nvrhi::Format motion = nvrhi::Format::RG16_FLOAT;
    nvrhi::Format output = nvrhi::Format::RGBA16_FLOAT;
    uint32_t inputWidth = 0, inputHeight = 0, outputWidth = 0, outputHeight = 0;
    bool operator==(const TemporalDesc& o) const
    {
        return color == o.color && depth == o.depth && motion == o.motion && output == o.output &&
            inputWidth == o.inputWidth && inputHeight == o.inputHeight &&
            outputWidth == o.outputWidth && outputHeight == o.outputHeight;
    }
};

// Motion vectors are (prevUV - currUV) in input UV units; the bridge converts them to MetalFX pixel space.
struct TemporalInputs
{
    nvrhi::ITexture* color = nullptr;
    nvrhi::ITexture* depth = nullptr;
    nvrhi::ITexture* motion = nullptr;
    nvrhi::ITexture* output = nullptr;
    float jitterX = 0.f, jitterY = 0.f; // pixels, sample offset inside the pixel
    float motionSign = 1.f;
    bool reset = false;
};

TemporalScaler* CreateTemporalScaler(nvrhi::IDevice* device, const TemporalDesc& desc);
void Destroy(TemporalScaler* scaler);
bool Encode(TemporalScaler* scaler, nvrhi::ICommandList* commandList, const TemporalInputs& inputs);

struct DenoisedDesc
{
    TemporalDesc base;
    nvrhi::Format diffuseAlbedo = nvrhi::Format::RGBA16_FLOAT;
    nvrhi::Format specularAlbedo = nvrhi::Format::RGBA16_FLOAT;
    nvrhi::Format normal = nvrhi::Format::RGBA16_FLOAT;
    nvrhi::Format roughness = nvrhi::Format::R16_FLOAT;
    bool operator==(const DenoisedDesc& o) const
    {
        return base == o.base && diffuseAlbedo == o.diffuseAlbedo && specularAlbedo == o.specularAlbedo &&
            normal == o.normal && roughness == o.roughness;
    }
};

struct DenoisedInputs
{
    TemporalInputs base;
    nvrhi::ITexture* diffuseAlbedo = nullptr;
    nvrhi::ITexture* specularAlbedo = nullptr;
    nvrhi::ITexture* normal = nullptr;
    nvrhi::ITexture* roughness = nullptr;
    float worldToView[16] = {}; // column-major float4x4
    float viewToClip[16] = {};
};

DenoisedScaler* CreateDenoisedScaler(nvrhi::IDevice* device, const DenoisedDesc& desc);
void Destroy(DenoisedScaler* scaler);
bool Encode(DenoisedScaler* scaler, nvrhi::ICommandList* commandList, const DenoisedInputs& inputs);

struct InterpolatorDesc
{
    nvrhi::Format color = nvrhi::Format::RGBA8_UNORM;
    nvrhi::Format output = nvrhi::Format::RGBA8_UNORM;
    nvrhi::Format depth = nvrhi::Format::D32;
    nvrhi::Format motion = nvrhi::Format::RG16_FLOAT;
    nvrhi::Format ui = nvrhi::Format::RGBA8_UNORM;
    uint32_t inputWidth = 0, inputHeight = 0, outputWidth = 0, outputHeight = 0;
    bool operator==(const InterpolatorDesc& o) const
    {
        return color == o.color && output == o.output && depth == o.depth && motion == o.motion && ui == o.ui &&
            inputWidth == o.inputWidth && inputHeight == o.inputHeight &&
            outputWidth == o.outputWidth && outputHeight == o.outputHeight;
    }
};

struct InterpolatorInputs
{
    nvrhi::ITexture* color = nullptr;
    nvrhi::ITexture* prevColor = nullptr;
    nvrhi::ITexture* depth = nullptr;
    nvrhi::ITexture* motion = nullptr;
    nvrhi::ITexture* ui = nullptr;
    nvrhi::ITexture* output = nullptr;
    float jitterX = 0.f, jitterY = 0.f, motionSign = 1.f;
    float deltaTime = 0.f, nearPlane = 0.1f, farPlane = 1000.f, fovDegrees = 60.f, aspect = 1.f;
    bool reset = false;
};

FrameInterpolator* CreateFrameInterpolator(nvrhi::IDevice* device, const InterpolatorDesc& desc);
void Destroy(FrameInterpolator* interpolator);
bool Encode(FrameInterpolator* interpolator, nvrhi::ICommandList* commandList, const InterpolatorInputs& inputs);
}
