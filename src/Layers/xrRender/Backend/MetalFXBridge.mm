#define BOOL XRayWindowsBOOL
#include "Common/Common.hpp"
#include "xrCore/xrCore.h"
#include "MetalFXBridge.h"
#undef BOOL

#import <Metal/Metal.h>
#import <MetalFX/MetalFX.h>
#include <nvrhi/metal3.h>
#include <cstring>

namespace xray::render::mfx
{
namespace
{
id<MTLDevice> NativeDevice(nvrhi::IDevice* device)
{
    return device ? (__bridge id<MTLDevice>)device->getNativeObject(nvrhi::ObjectTypes::MTL3_Device).pointer : nil;
}

id<MTLTexture> NativeTexture(nvrhi::ITexture* texture)
{
    return texture ? (__bridge id<MTLTexture>)texture->getNativeObject(nvrhi::ObjectTypes::MTL3_Texture).pointer : nil;
}

nvrhi::metal3::ICommandList* NativeCommands(nvrhi::ICommandList* commandList)
{
    return commandList ? static_cast<nvrhi::metal3::ICommandList*>(
        commandList->getNativeObject(nvrhi::ObjectTypes::Nvrhi_Metal3_CommandList).pointer) : nullptr;
}

MTLPixelFormat Format(nvrhi::Format format)
{
    return nvrhi::metal3::convertFormat(format);
}

simd_float4x4 Matrix(const float (&m)[16])
{
    simd_float4x4 result;
    std::memcpy(&result, m, sizeof(result));
    return result;
}
}

struct TemporalScaler
{
    id<MTLFXTemporalScaler> scaler = nil;
    TemporalDesc desc;
};

struct DenoisedScaler
{
    id scaler = nil; // id<MTLFXTemporalDenoisedScaler>, macOS 26+
    DenoisedDesc desc;
};

struct FrameInterpolator
{
    id interpolator = nil; // id<MTLFXFrameInterpolator>, macOS 26+
    InterpolatorDesc desc;
};

bool IsSupported(nvrhi::IDevice* device, Feature feature)
{
    @autoreleasepool
    {
        id<MTLDevice> native = NativeDevice(device);
        if (!native)
            return false;
        switch (feature)
        {
        case Feature::TemporalScaler:
            return [MTLFXTemporalScalerDescriptor supportsDevice:native];
        case Feature::DenoisedScaler:
            if (@available(macOS 26.0, *))
                return [MTLFXTemporalDenoisedScalerDescriptor supportsDevice:native];
            return false;
        case Feature::FrameInterpolator:
            if (@available(macOS 26.0, *))
                return [MTLFXFrameInterpolatorDescriptor supportsDevice:native];
            return false;
        }
        return false;
    }
}

float MaxScale(nvrhi::IDevice* device)
{
    id<MTLDevice> native = NativeDevice(device);
    if (!native)
        return 1.f;
    if (@available(macOS 14.0, *))
        return [MTLFXTemporalScalerDescriptor supportedInputContentMaxScaleForDevice:native];
    return 2.f;
}

TemporalScaler* CreateTemporalScaler(nvrhi::IDevice* device, const TemporalDesc& desc)
{
    @autoreleasepool
    {
        id<MTLDevice> native = NativeDevice(device);
        if (!native)
            return nullptr;
        MTLFXTemporalScalerDescriptor* d = [MTLFXTemporalScalerDescriptor new];
        d.colorTextureFormat = Format(desc.color);
        d.depthTextureFormat = Format(desc.depth);
        d.motionTextureFormat = Format(desc.motion);
        d.outputTextureFormat = Format(desc.output);
        d.inputWidth = desc.inputWidth;
        d.inputHeight = desc.inputHeight;
        d.outputWidth = desc.outputWidth;
        d.outputHeight = desc.outputHeight;
        // Scene color is linear HDR before the engine's exposure pass.
        d.autoExposureEnabled = YES;
        id<MTLFXTemporalScaler> scaler = [d newTemporalScalerWithDevice:native];
        if (!scaler)
        {
            Msg("! [MetalFX] temporal scaler creation failed (%ux%u -> %ux%u)", desc.inputWidth, desc.inputHeight,
                desc.outputWidth, desc.outputHeight);
            return nullptr;
        }
        auto* result = xr_new<TemporalScaler>();
        result->scaler = scaler;
        result->desc = desc;
        Msg("* [MetalFX] temporal scaler %ux%u -> %ux%u", desc.inputWidth, desc.inputHeight, desc.outputWidth,
            desc.outputHeight);
        return result;
    }
}

void Destroy(TemporalScaler* scaler)
{
    if (scaler)
    {
        scaler->scaler = nil;
        xr_delete(scaler);
    }
}

bool Encode(TemporalScaler* scaler, nvrhi::ICommandList* commandList, const TemporalInputs& in)
{
    auto* commands = NativeCommands(commandList);
    if (!scaler || !scaler->scaler || !commands)
        return false;
    id<MTLTexture> color = NativeTexture(in.color);
    id<MTLTexture> depth = NativeTexture(in.depth);
    id<MTLTexture> motion = NativeTexture(in.motion);
    id<MTLTexture> output = NativeTexture(in.output);
    if (!color || !depth || !motion || !output)
        return false;
    id<MTLFXTemporalScaler> fx = scaler->scaler;
    const float mvScaleX = float(scaler->desc.inputWidth) * in.motionSign;
    const float mvScaleY = float(scaler->desc.inputHeight) * in.motionSign;
    const float jitterX = in.jitterX, jitterY = in.jitterY;
    const bool reset = in.reset;
    commands->encodeExternal(^(id<MTLCommandBuffer> commandBuffer, id<MTLFence> fence) {
        fx.colorTexture = color;
        fx.depthTexture = depth;
        fx.motionTexture = motion;
        fx.outputTexture = output;
        fx.depthReversed = YES;
        fx.inputContentWidth = scaler->desc.inputWidth;
        fx.inputContentHeight = scaler->desc.inputHeight;
        fx.jitterOffsetX = jitterX;
        fx.jitterOffsetY = jitterY;
        fx.motionVectorScaleX = mvScaleX;
        fx.motionVectorScaleY = mvScaleY;
        fx.reset = reset;
        fx.fence = fence;
        [fx encodeToCommandBuffer:commandBuffer];
    });
    return true;
}

DenoisedScaler* CreateDenoisedScaler(nvrhi::IDevice* device, const DenoisedDesc& desc)
{
    if (@available(macOS 26.0, *))
    {
        @autoreleasepool
        {
            id<MTLDevice> native = NativeDevice(device);
            if (!native)
                return nullptr;
            MTLFXTemporalDenoisedScalerDescriptor* d = [MTLFXTemporalDenoisedScalerDescriptor new];
            d.colorTextureFormat = Format(desc.base.color);
            d.depthTextureFormat = Format(desc.base.depth);
            d.motionTextureFormat = Format(desc.base.motion);
            d.outputTextureFormat = Format(desc.base.output);
            d.diffuseAlbedoTextureFormat = Format(desc.diffuseAlbedo);
            d.specularAlbedoTextureFormat = Format(desc.specularAlbedo);
            d.normalTextureFormat = Format(desc.normal);
            d.roughnessTextureFormat = Format(desc.roughness);
            d.inputWidth = desc.base.inputWidth;
            d.inputHeight = desc.base.inputHeight;
            d.outputWidth = desc.base.outputWidth;
            d.outputHeight = desc.base.outputHeight;
            d.autoExposureEnabled = YES;
            id<MTLFXTemporalDenoisedScaler> scaler = [d newTemporalDenoisedScalerWithDevice:native];
            if (!scaler)
            {
                Msg("! [MetalFX] denoised scaler creation failed (%ux%u -> %ux%u)", desc.base.inputWidth,
                    desc.base.inputHeight, desc.base.outputWidth, desc.base.outputHeight);
                return nullptr;
            }
            auto* result = xr_new<DenoisedScaler>();
            result->scaler = scaler;
            result->desc = desc;
            Msg("* [MetalFX] denoised scaler %ux%u -> %ux%u", desc.base.inputWidth, desc.base.inputHeight,
                desc.base.outputWidth, desc.base.outputHeight);
            return result;
        }
    }
    return nullptr;
}

void Destroy(DenoisedScaler* scaler)
{
    if (scaler)
    {
        scaler->scaler = nil;
        xr_delete(scaler);
    }
}

bool Encode(DenoisedScaler* scaler, nvrhi::ICommandList* commandList, const DenoisedInputs& in)
{
    if (@available(macOS 26.0, *))
    {
        auto* commands = NativeCommands(commandList);
        if (!scaler || !scaler->scaler || !commands)
            return false;
        id<MTLTexture> color = NativeTexture(in.base.color);
        id<MTLTexture> depth = NativeTexture(in.base.depth);
        id<MTLTexture> motion = NativeTexture(in.base.motion);
        id<MTLTexture> output = NativeTexture(in.base.output);
        id<MTLTexture> diffuse = NativeTexture(in.diffuseAlbedo);
        id<MTLTexture> specular = NativeTexture(in.specularAlbedo);
        id<MTLTexture> normal = NativeTexture(in.normal);
        id<MTLTexture> roughness = NativeTexture(in.roughness);
        if (!color || !depth || !motion || !output || !diffuse || !specular || !normal || !roughness)
            return false;
        id<MTLFXTemporalDenoisedScaler> fx = scaler->scaler;
        const float mvScaleX = float(scaler->desc.base.inputWidth) * in.base.motionSign;
        const float mvScaleY = float(scaler->desc.base.inputHeight) * in.base.motionSign;
        const float jitterX = in.base.jitterX, jitterY = in.base.jitterY;
        const bool reset = in.base.reset;
        const simd_float4x4 worldToView = Matrix(in.worldToView);
        const simd_float4x4 viewToClip = Matrix(in.viewToClip);
        commands->encodeExternal(^(id<MTLCommandBuffer> commandBuffer, id<MTLFence> fence) {
            fx.colorTexture = color;
            fx.depthTexture = depth;
            fx.motionTexture = motion;
            fx.outputTexture = output;
            fx.diffuseAlbedoTexture = diffuse;
            fx.specularAlbedoTexture = specular;
            fx.normalTexture = normal;
            fx.roughnessTexture = roughness;
            fx.depthReversed = YES;
            fx.jitterOffsetX = jitterX;
            fx.jitterOffsetY = jitterY;
            fx.motionVectorScaleX = mvScaleX;
            fx.motionVectorScaleY = mvScaleY;
            fx.shouldResetHistory = reset;
            fx.worldToViewMatrix = worldToView;
            fx.viewToClipMatrix = viewToClip;
            fx.fence = fence;
            [fx encodeToCommandBuffer:commandBuffer];
        });
        return true;
    }
    return false;
}

FrameInterpolator* CreateFrameInterpolator(nvrhi::IDevice* device, const InterpolatorDesc& desc)
{
    if (@available(macOS 26.0, *))
    {
        @autoreleasepool
        {
            id<MTLDevice> native = NativeDevice(device);
            if (!native)
                return nullptr;
            MTLFXFrameInterpolatorDescriptor* d = [MTLFXFrameInterpolatorDescriptor new];
            d.colorTextureFormat = Format(desc.color);
            d.outputTextureFormat = Format(desc.output);
            d.depthTextureFormat = Format(desc.depth);
            d.motionTextureFormat = Format(desc.motion);
            d.uiTextureFormat = Format(desc.ui);
            d.inputWidth = desc.inputWidth;
            d.inputHeight = desc.inputHeight;
            d.outputWidth = desc.outputWidth;
            d.outputHeight = desc.outputHeight;
            id<MTLFXFrameInterpolator> interpolator = [d newFrameInterpolatorWithDevice:native];
            if (!interpolator)
            {
                Msg("! [MetalFX] frame interpolator creation failed (%ux%u -> %ux%u)", desc.inputWidth,
                    desc.inputHeight, desc.outputWidth, desc.outputHeight);
                return nullptr;
            }
            auto* result = xr_new<FrameInterpolator>();
            result->interpolator = interpolator;
            result->desc = desc;
            Msg("* [MetalFX] frame interpolator %ux%u -> %ux%u", desc.inputWidth, desc.inputHeight,
                desc.outputWidth, desc.outputHeight);
            return result;
        }
    }
    return nullptr;
}

void Destroy(FrameInterpolator* interpolator)
{
    if (interpolator)
    {
        interpolator->interpolator = nil;
        xr_delete(interpolator);
    }
}

bool Encode(FrameInterpolator* interpolator, nvrhi::ICommandList* commandList, const InterpolatorInputs& in)
{
    if (@available(macOS 26.0, *))
    {
        auto* commands = NativeCommands(commandList);
        if (!interpolator || !interpolator->interpolator || !commands)
            return false;
        id<MTLTexture> color = NativeTexture(in.color);
        id<MTLTexture> prevColor = NativeTexture(in.prevColor);
        id<MTLTexture> depth = NativeTexture(in.depth);
        id<MTLTexture> motion = NativeTexture(in.motion);
        id<MTLTexture> ui = NativeTexture(in.ui);
        id<MTLTexture> output = NativeTexture(in.output);
        if (!color || !prevColor || !depth || !motion || !output)
            return false;
        id<MTLFXFrameInterpolator> fx = interpolator->interpolator;
        const float mvScaleX = float(interpolator->desc.inputWidth) * in.motionSign;
        const float mvScaleY = float(interpolator->desc.inputHeight) * in.motionSign;
        const InterpolatorInputs values = in;
        commands->encodeExternal(^(id<MTLCommandBuffer> commandBuffer, id<MTLFence> fence) {
            fx.colorTexture = color;
            fx.prevColorTexture = prevColor;
            fx.depthTexture = depth;
            fx.motionTexture = motion;
            fx.outputTexture = output;
            fx.uiTexture = ui;
            fx.uiTextureComposited = NO;
            fx.motionVectorScaleX = mvScaleX;
            fx.motionVectorScaleY = mvScaleY;
            fx.jitterOffsetX = values.jitterX;
            fx.jitterOffsetY = values.jitterY;
            fx.deltaTime = values.deltaTime;
            fx.nearPlane = values.nearPlane;
            fx.farPlane = values.farPlane;
            fx.fieldOfView = values.fovDegrees;
            fx.aspectRatio = values.aspect;
            fx.depthReversed = YES;
            fx.shouldResetHistory = values.reset;
            fx.fence = fence;
            [fx encodeToCommandBuffer:commandBuffer];
        });
        return true;
    }
    return false;
}
}
