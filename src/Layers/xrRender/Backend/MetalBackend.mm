#define BOOL XRayWindowsBOOL
#include "Common/Common.hpp"
#include "xrCore/xrCore.h"
#include "MetalBackend.h"
#include "SubmitTokenRing.h"
#include "BackendCompletion.h"
#include "BindlessTextureRegistry.h"
#undef BOOL

#import <AppKit/AppKit.h>
#include <nvrhi/metal3.h>
#include <nvrhi/validation.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_metal.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

extern "C" void* objc_autoreleasePoolPush(void);
extern "C" void objc_autoreleasePoolPop(void* pool);

struct MetalBackend::Impl final : nvrhi::IMessageCallback {
    struct Pool {
        xr_vector<nvrhi::CommandListHandle> lists;
        u32 used = 0;
    };
    struct Submitted {
        id<MTLCommandBuffer> commands = nil;
        nvrhi::CommandQueue queue = nvrhi::CommandQueue::Graphics;
        u64 ticket = 0;
    };
    struct Frame {
        Pool graphics;
        Pool compute;
        xr_vector<Submitted> submitted;
        nvrhi::TextureHandle texture;
        id<CAMetalDrawable> drawable = nil;
        id<MTLCommandBuffer> completion = nil;
    };

    std::atomic<DeviceState> state{DeviceState::Lost};
    SDL_Window* window = nullptr;
    SDL_MetalView view = nullptr;
    CAMetalLayer* layer = nil;
    id<MTLDevice> nativeDevice = nil;
    id<MTLCommandQueue> queue = nil;
    id<MTLCommandQueue> computeQueue = nil;
    nvrhi::DeviceHandle nativeNvrhiDevice;
    nvrhi::DeviceHandle device;
    nvrhi::CommandListHandle uploads;
    id<MTLCommandBuffer> uploadCompletion = nil;
    Frame frames[3];
    nvrhi::ICommandList* currentGraphics = nullptr;
    SubmitTokenRing tokens;
    SubmitWaitList graphicsWaits;
    bool asyncCompute = false;
    QueueTimings queueTimings = {};
    static constexpr u32 MaxBindlessTextures = 65536;
    xray::render::backend::BindlessTextureRegistry bindless;
    Capabilities capabilities;
    std::mutex queueMutex;
    xray::render::backend::SubmissionTracker completion;
    u32 currentFrame = 0;
    u32 width = 0;
    u32 height = 0;
    u32 debugDepth = 0;
    void* framePool = nullptr;
    xr_string shaderLibraryCacheDirectory;
    xr_string pipelineArchivePath;
    bool initialized = false;
    bool inFrame = false;
    bool readyToPresent = false;
    bool hdrOutput = false;
    nvrhi::ITexture* presentFollowup = nullptr;
    id<MTLCommandBuffer> followupCompletion = nil;
    CFTimeInterval lastPresentTime = 0;

    MTLPixelFormat outputPixelFormat() const {
        return hdrOutput ? MTLPixelFormatRGBA16Float : MTLPixelFormatBGRA8Unorm;
    }

    nvrhi::Format outputFormat() const {
        return hdrOutput ? nvrhi::Format::RGBA16_FLOAT : nvrhi::Format::BGRA8_UNORM;
    }

    void configureOutput() {
        layer.pixelFormat = outputPixelFormat();
        layer.wantsExtendedDynamicRangeContent = hdrOutput;
        CGColorSpaceRef outputColorSpace = CGColorSpaceCreateWithName(
            hdrOutput ? kCGColorSpaceExtendedLinearSRGB : kCGColorSpaceSRGB);
        layer.colorspace = outputColorSpace;
        CGColorSpaceRelease(outputColorSpace);
    }

    NSScreen* outputScreen() const {
        NSWindow* nsWindow = window
            ? (__bridge NSWindow*)SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr)
            : nil;
        NSScreen* screen = nsWindow ? nsWindow.screen : nil;
        return screen ? screen : NSScreen.mainScreen;
    }

    float headroom(bool potential) const {
        NSScreen* screen = outputScreen();
        if (!screen)
            return 1.0f;
        if (@available(macOS 10.15, *)) {
            const CGFloat value = potential
                ? screen.maximumPotentialExtendedDynamicRangeColorComponentValue
                : screen.maximumExtendedDynamicRangeColorComponentValue;
            return std::max(1.0f, float(value));
        }
        return 1.0f;
    }

    nvrhi::ICommandList* acquire(Pool& pool, nvrhi::CommandQueue queueType) {
        if (pool.used < pool.lists.size())
            return pool.lists[pool.used++].Get();
        nvrhi::CommandListParameters params;
        params.enableImmediateExecution = false;
        params.queueType = queueType;
        nvrhi::CommandListHandle commands = device->createCommandList(params);
        if (!commands) {
            fail("Unable to create a Metal command list.");
            return nullptr;
        }
        pool.lists.push_back(commands);
        ++pool.used;
        return commands.Get();
    }

    u32 submit(nvrhi::ICommandList* commands, nvrhi::CommandQueue queueType, const SubmitWaitList& waits) {
        const u32 token = tokens.Issue(queueType);
        for (u32 i = 0; i < waits.count; ++i)
            tokens.WaitFor(device, queueType, waits.tokens[i]);
        id<MTLCommandBuffer> native = nativeCommands(commands);
        const u64 ticket = completion.RegisterTicket(queueType);
        const u64 instance = device->executeCommandList(commands, queueType);
        if (!instance) {
            completion.CancelTicket(ticket);
            fail("NVRHI rejected a Metal command list submission.");
            return token;
        }
        tokens.Resolve(token, queueType, instance);
        completion.ArmTicket(ticket);
        if (native)
            frames[currentFrame].submitted.push_back({native, queueType, ticket});
        return token;
    }

    void collectQueueTimings(Frame& frame) {
        QueueTimings t = {};
        double first = 0.0, last = 0.0;
        for (const Submitted& s : frame.submitted) {
            const double start = s.commands.GPUStartTime, end = s.commands.GPUEndTime;
            if (end <= start)
                continue;
            first = first == 0.0 ? start : std::min(first, start);
            last = std::max(last, end);
            const u64 us = u64((end - start) * 1e6);
            if (s.queue == nvrhi::CommandQueue::Compute) {
                t.computeUs += us;
                for (const Submitted& g : frame.submitted) {
                    if (g.queue != nvrhi::CommandQueue::Graphics)
                        continue;
                    const double lo = std::max(start, double(g.commands.GPUStartTime));
                    const double hi = std::min(end, double(g.commands.GPUEndTime));
                    if (hi > lo)
                        t.overlapUs += u64((hi - lo) * 1e6);
                }
            } else {
                t.graphicsUs += us;
            }
        }
        if (last > first)
            t.spanUs = u64((last - first) * 1e6);
        queueTimings = t;
    }
    void message(nvrhi::MessageSeverity severity, const char* text) override {
        if (severity == nvrhi::MessageSeverity::Fatal)
            state.store(DeviceState::Lost);
        if (severity >= nvrhi::MessageSeverity::Error) {
            Msg("! [MetalBackend] ERROR: %s", text);
        } else if (severity == nvrhi::MessageSeverity::Warning) {
            Msg("! [MetalBackend] WARNING: %s", text);
        } else {
            Msg("* [MetalBackend] %s", text);
        }
    }

    void fail(const char* text) {
        state.store(DeviceState::Lost);
        message(nvrhi::MessageSeverity::Error, text);
    }

    bool checkCompletion(id<MTLCommandBuffer> commands, bool wait) {
        if (!commands)
            return true;
        if (wait)
            [commands waitUntilCompleted];
        if (commands.status == MTLCommandBufferStatusError) {
            for (const auto& frame : frames)
            {
                for (const auto& submitted : frame.submitted)
                {
                    if (submitted.commands == commands)
                        completion.CancelTicket(submitted.ticket);
                }
            }
            const char* error = commands.error.localizedDescription.UTF8String;
            fail(error ? error : "Native Metal command buffer failed without an error description.");
            return false;
        }
        if (wait && commands.status != MTLCommandBufferStatusCompleted) {
            fail("Native Metal completion wait returned before command buffer completion.");
            return false;
        }
        return true;
    }

    void collect() {
        for (const Frame& frame : frames)
            checkCompletion(frame.completion, false);
        checkCompletion(followupCompletion, false);
        checkCompletion(uploadCompletion, false);
        if (device)
            device->runGarbageCollection();
    }

    bool updateDrawableSize() {
        int pixelWidth = 0;
        int pixelHeight = 0;
        if (!SDL_GetWindowSizeInPixels(window, &pixelWidth, &pixelHeight)) {
            Msg("! [MetalBackend] SDL_GetWindowSizeInPixels: %s", SDL_GetError());
            fail("Unable to query the Metal window pixel dimensions.");
            return false;
        }
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)
            return false;
        width = pixelWidth > 0 ? static_cast<u32>(pixelWidth) : 0;
        height = pixelHeight > 0 ? static_cast<u32>(pixelHeight) : 0;
        if (!width || !height) {
            DeviceState expected = DeviceState::Normal;
            state.compare_exchange_strong(expected, DeviceState::NeedReset);
            return false;
        }
        const CGSize size = CGSizeMake(width, height);
        if (!CGSizeEqualToSize(layer.drawableSize, size))
            layer.drawableSize = size;
        const float scale = SDL_GetWindowPixelDensity(window);
        if (scale > 0.f)
            layer.contentsScale = scale;
        DeviceState expected = DeviceState::NeedReset;
        state.compare_exchange_strong(expected, DeviceState::Normal);
        return true;
    }

    id<MTLCommandBuffer> nativeCommands(nvrhi::ICommandList* commands) {
        auto* native = static_cast<nvrhi::metal3::ICommandList*>(
            commands->getNativeObject(nvrhi::ObjectTypes::Nvrhi_Metal3_CommandList).pointer);
        if (!native) {
            fail("Unable to access the native Metal command list.");
            return nil;
        }
        return native->getNativeCommandBuffer();
    }

    void drainFramePool() {
        if (framePool) {
            void* pool = framePool;
            framePool = nullptr;
            objc_autoreleasePoolPop(pool);
        }
    }
};

MetalBackend::MetalBackend() : m_impl(xr_new<Impl>()) {}

MetalBackend::~MetalBackend() {
    Shutdown();
    xr_delete(m_impl);
}

bool MetalBackend::Initialize(SDL_Window* window, u32 width, u32 height, bool enableValidation) {
    @autoreleasepool {
        Impl& impl = *m_impl;
        if (impl.initialized || impl.view || impl.device) {
            Msg("! [MetalBackend] Already initialized");
            return false;
        }
        if (!window || !SDL_IsMainThread()) {
            impl.fail("Initialization requires an SDL window on the main thread.");
            return false;
        }
        impl.state.store(DeviceState::Normal);
        impl.window = window;
        impl.nativeDevice = MTLCreateSystemDefaultDevice();
        if (!impl.nativeDevice || ![impl.nativeDevice supportsFamily:MTLGPUFamilyMetal3] ||
            impl.nativeDevice.argumentBuffersSupport < MTLArgumentBuffersTier2) {
            impl.fail("Native Metal requires a Metal 3 GPU with argument buffers tier 2.");
            Shutdown();
            return false;
        }
        impl.queue = [impl.nativeDevice newCommandQueue];
        if (!impl.queue || impl.queue.device != impl.nativeDevice) {
            impl.fail("Unable to create a matching native Metal command queue.");
            Shutdown();
            return false;
        }
        impl.queue.label = @"OpenXRay Metal graphics and presentation";
        impl.asyncCompute = !strstr(Core.Params, "-no_async_compute");
        if (impl.asyncCompute) {
            impl.computeQueue = [impl.nativeDevice newCommandQueue];
            if (!impl.computeQueue) {
                Msg("! [MetalBackend] Unable to create the compute queue, async compute disabled");
                impl.asyncCompute = false;
            } else {
                impl.computeQueue.label = @"OpenXRay Metal async compute";
            }
        }
        impl.view = SDL_Metal_CreateView(window);
        if (!impl.view) {
            Msg("! [MetalBackend] SDL_Metal_CreateView: %s", SDL_GetError());
            impl.fail("Unable to create the SDL Metal view.");
            Shutdown();
            return false;
        }
        impl.layer = (__bridge CAMetalLayer*)SDL_Metal_GetLayer(impl.view);
        if (!impl.layer) {
            impl.fail("SDL Metal view has no CAMetalLayer.");
            Shutdown();
            return false;
        }
        impl.layer.device = impl.nativeDevice;
        impl.configureOutput();
        impl.layer.framebufferOnly = NO;
        impl.layer.opaque = YES;
        impl.layer.maximumDrawableCount = GetBackBufferCount();
        impl.layer.allowsNextDrawableTimeout = YES;
        impl.layer.displaySyncEnabled = YES;

        string_path cachePath;
        if (FS.update_path(cachePath, "$app_data_root$", "shaders_cache_fg" DELIMITER "metal" DELIMITER "libraries", false))
        {
            convert_path_separators(cachePath);
            impl.shaderLibraryCacheDirectory = cachePath;
        }
        if (FS.update_path(cachePath, "$app_data_root$", "shaders_cache_fg" DELIMITER "metal" DELIMITER "pipelines.metalarchive", false))
        {
            convert_path_separators(cachePath);
            impl.pipelineArchivePath = cachePath;
        }

        nvrhi::metal3::DeviceDesc desc;
        desc.pDevice = impl.nativeDevice;
        desc.commonQueue = impl.queue;
        desc.computeQueue = impl.computeQueue;
        desc.errorCB = &impl;
        desc.shaderLibraryCacheDirectory = impl.shaderLibraryCacheDirectory.empty() ? nullptr : impl.shaderLibraryCacheDirectory.c_str();
        desc.pipelineArchivePath = impl.pipelineArchivePath.empty() ? nullptr : impl.pipelineArchivePath.c_str();
        impl.nativeNvrhiDevice = nvrhi::metal3::createDevice(desc);
        if (!impl.nativeNvrhiDevice) {
            impl.fail("Unable to create the NVRHI Metal device.");
            Shutdown();
            return false;
        }
        impl.device = enableValidation ? nvrhi::validation::createValidationLayer(impl.nativeNvrhiDevice) : impl.nativeNvrhiDevice;
        if (!impl.device || !impl.device->queryFeatureSupport(nvrhi::Feature::DeferredCommandLists)) {
            impl.fail("NVRHI Metal device requires deferred command list support.");
            Shutdown();
            return false;
        }
        impl.completion.Initialize(impl.device);
        nvrhi::CommandListParameters params;
        params.enableImmediateExecution = false;
        for (Impl::Frame& frame : impl.frames) {
            if (!impl.acquire(frame.graphics, nvrhi::CommandQueue::Graphics)
                || (impl.asyncCompute && !impl.acquire(frame.compute, nvrhi::CommandQueue::Compute))) {
                Shutdown();
                return false;
            }
            frame.graphics.used = 0;
            frame.compute.used = 0;
        }
        impl.currentGraphics = impl.frames[0].graphics.lists[0].Get();
        impl.uploads = impl.device->createCommandList(params);
        if (!impl.uploads) {
            impl.fail("Unable to create the Metal upload command list.");
            Shutdown();
            return false;
        }
        if (!impl.bindless.Initialize(impl.device, this, Impl::MaxBindlessTextures)) {
            impl.fail("Unable to create the native bindless texture table.");
            Shutdown();
            return false;
        }
        impl.initialized = true;
        UpdateCapabilities();
        ResizeSwapChain(width, height);
        if (impl.state.load() == DeviceState::Lost) {
            Shutdown();
            return false;
        }
        Msg("* [MetalBackend] Native Metal initialized on %s (%ux%u pixels, validation %s, async compute %s)",
            impl.nativeDevice.name.UTF8String, impl.width, impl.height, enableValidation ? "enabled" : "disabled",
            impl.asyncCompute ? "on" : "off");
        return true;
    }
}

void MetalBackend::Shutdown() {
    @autoreleasepool {
        Impl& impl = *m_impl;
        if (impl.inFrame) {
            while (impl.debugDepth)
                EndDebugEvent();
            impl.currentGraphics->close();
            impl.inFrame = false;
        }
        WaitForIdle();
        SavePipelineCache();
        impl.bindless.Shutdown();
        impl.completion.Shutdown();
        for (Impl::Frame& frame : impl.frames) {
            frame.graphics = {};
            frame.compute = {};
            frame.submitted.clear();
            frame.texture = nullptr;
            frame.drawable = nil;
            frame.completion = nil;
        }
        impl.currentGraphics = nullptr;
        impl.graphicsWaits.Clear();
        impl.uploads = nullptr;
        impl.uploadCompletion = nil;
        impl.device = nullptr;
        impl.nativeNvrhiDevice = nullptr;
        impl.layer.device = nil;
        impl.layer = nil;
        if (impl.view) {
            SDL_Metal_DestroyView(impl.view);
            impl.view = nullptr;
        }
        impl.queue = nil;
        impl.computeQueue = nil;
        impl.nativeDevice = nil;
        impl.window = nullptr;
        impl.currentFrame = 0;
        impl.width = 0;
        impl.height = 0;
        impl.debugDepth = 0;
        impl.readyToPresent = false;
        impl.shaderLibraryCacheDirectory.clear();
        impl.pipelineArchivePath.clear();
        impl.initialized = false;
        impl.state.store(DeviceState::Lost);
    }
    m_impl->drainFramePool();
}

void MetalBackend::SavePipelineCache() {
    @autoreleasepool {
        Impl& impl = *m_impl;
        if (!impl.nativeNvrhiDevice)
            return;
        nvrhi::metal3::IDevice* device = static_cast<nvrhi::metal3::IDevice*>(impl.nativeNvrhiDevice.Get());
        if (!device || !device->serializePipelineArchive())
            Msg("! [MetalBackend] Failed to write the Metal pipeline archive");
    }
}

bool MetalBackend::IsInitialized() const { return m_impl->initialized; }
bool MetalBackend::IsInFrame() const { return m_impl->inFrame; }
nvrhi::IDevice* MetalBackend::GetDevice() const { return m_impl->device.Get(); }
nvrhi::ICommandList* MetalBackend::GetCommandList() const {
    return m_impl->initialized ? m_impl->currentGraphics : nullptr;
}

DeviceState MetalBackend::GetDeviceState() const {
    @autoreleasepool {
        std::lock_guard<std::mutex> lock(m_impl->queueMutex);
        m_impl->collect();
        return m_impl->initialized ? m_impl->state.load() : DeviceState::Lost;
    }
}

IRenderBackend::MemoryBudget MetalBackend::GetMemoryBudget() const
{
    MemoryBudget result;
    @autoreleasepool
    {
        id<MTLDevice> device = m_impl->nativeDevice;
        if (device)
        {
            result.budgetBytes = device.recommendedMaxWorkingSetSize;
            result.usageBytes = device.currentAllocatedSize;
            result.bufferRangeBytes = device.maxBufferLength;
            result.usageKnown = true;
        }
    }
    return result;
}

void MetalBackend::WaitForIdle() {
    @autoreleasepool {
        Impl& impl = *m_impl;
        std::lock_guard<std::mutex> lock(impl.queueMutex);
        if (impl.device && !impl.device->waitForIdle())
            impl.fail("Waiting for the Metal device detected failed GPU work.");
        for (Impl::Frame& frame : impl.frames)
            impl.checkCompletion(frame.completion, true);
        impl.checkCompletion(impl.followupCompletion, true);
        impl.checkCompletion(impl.uploadCompletion, true);
        impl.collect();
    }
}

void MetalBackend::RunGarbageCollection() {
    @autoreleasepool {
        Impl& impl = *m_impl;
        std::lock_guard<std::mutex> lock(impl.queueMutex);
        if (impl.device)
            impl.device->runGarbageCollection();
    }
}

void MetalBackend::BeginFrame() {
    ZoneScopedN("Metal::BeginFrame");
    @autoreleasepool {
        Impl& impl = *m_impl;
        impl.completion.DiscardOpenLeases();
        if (!impl.initialized || impl.state.load() == DeviceState::Lost)
            return;
        impl.bindless.BeginFrame();
        if (impl.inFrame || impl.readyToPresent) {
            impl.fail("BeginFrame requires the previous frame to be ended and presented.");
            return;
        }
        if (SDL_GetWindowFlags(impl.window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN))
            return;
        std::unique_lock<std::mutex> lock(impl.queueMutex, std::defer_lock);
        {
            ZoneScopedN("Metal::QueueLock");
            lock.lock();
        }
        {
            ZoneScopedN("Metal::Collect");
            impl.collect();
        }
        if (impl.state.load() == DeviceState::Lost || !impl.updateDrawableSize())
            return;
        Impl::Frame& frame = impl.frames[impl.currentFrame];
        {
            ZoneScopedN("Metal::FrameSlotWait");
            if (!impl.checkCompletion(frame.completion, true))
                return;
            for (const Impl::Submitted& submitted : frame.submitted)
                if (!impl.checkCompletion(submitted.commands, true))
                    return;
        }
        {
            ZoneScopedN("Metal::GC");
            impl.collectQueueTimings(frame);
            frame.submitted.clear();
            frame.graphics.used = 0;
            frame.compute.used = 0;
            frame.completion = nil;
            frame.texture = nullptr;
            frame.drawable = nil;
            impl.device->runGarbageCollection();
        }
        if (impl.state.load() == DeviceState::Lost)
            return;
        {
            ZoneScopedN("Metal::NextDrawable");
            frame.drawable = [impl.layer nextDrawable];
        }
        if (!frame.drawable) {
            DeviceState expected = DeviceState::Normal;
            impl.state.compare_exchange_strong(expected, DeviceState::NeedReset);
            return;
        }
        id<MTLTexture> texture = frame.drawable.texture;
        if (!texture || texture.pixelFormat != impl.outputPixelFormat() || !texture.width || !texture.height) {
            impl.fail("The Metal drawable does not match the configured output pixel format.");
            frame.drawable = nil;
            return;
        }
        impl.width = static_cast<u32>(texture.width);
        impl.height = static_cast<u32>(texture.height);
        nvrhi::TextureDesc desc;
        desc.width = impl.width;
        desc.height = impl.height;
        desc.format = impl.outputFormat();
        desc.isRenderTarget = true;
        desc.isShaderResource = false;
        desc.initialState = nvrhi::ResourceStates::Present;
        desc.keepInitialState = true;
        desc.debugName = "Metal presentation drawable";
        frame.texture = impl.device->createHandleForNativeTexture(nvrhi::ObjectTypes::MTL3_Texture,
            nvrhi::Object((__bridge void*)texture), desc);
        if (!frame.texture) {
            impl.fail("Unable to wrap the native Metal drawable texture.");
            frame.drawable = nil;
            return;
        }
        {
            ZoneScopedN("Metal::CommandListOpen");
            impl.currentGraphics = impl.acquire(frame.graphics, nvrhi::CommandQueue::Graphics);
            if (!impl.currentGraphics)
                return;
            impl.graphicsWaits.Clear();
            impl.currentGraphics->open();
        }
        if (impl.state.load() == DeviceState::Lost) {
            frame.texture = nullptr;
            frame.drawable = nil;
            return;
        }
        impl.inFrame = true;
    }
    m_impl->framePool = objc_autoreleasePoolPush();
}

void MetalBackend::EndFrame() {
    @autoreleasepool {
        Impl& impl = *m_impl;
        if (!impl.inFrame)
        {
            impl.completion.DiscardOpenLeases();
            return;
        }
        while (impl.debugDepth)
            EndDebugEvent();
        impl.currentGraphics->close();
        impl.inFrame = false;
        if (impl.state.load() != DeviceState::Lost) {
            std::lock_guard<std::mutex> lock(impl.queueMutex);
            impl.submit(impl.currentGraphics, nvrhi::CommandQueue::Graphics, impl.graphicsWaits);
            impl.graphicsWaits.Clear();
            if (impl.state.load() != DeviceState::Lost)
                impl.readyToPresent = true;
        }
        if (impl.state.load() == DeviceState::Lost)
            impl.completion.DiscardOpenLeases();
        else
            impl.completion.CloseOpenLeases();
    }
    m_impl->drainFramePool();
}

void MetalBackend::SetPresentFollowup(nvrhi::ITexture* texture) {
    m_impl->presentFollowup = texture;
}

void MetalBackend::Present(bool vsync) {
    @autoreleasepool {
        Impl& impl = *m_impl;
        if (!impl.initialized || !impl.readyToPresent || impl.state.load() == DeviceState::Lost)
            return;
        const NSInteger fps = NSScreen.mainScreen.maximumFramesPerSecond > 0 ? NSScreen.mainScreen.maximumFramesPerSecond : 60;
        // Game cannot hold 60 fps with framegen here, so lock each displayed frame to two 120 Hz refreshes / one 60 Hz refresh.
        const NSInteger holds = fps >= 90 ? 2 : 1;
        CFTimeInterval interval = double(holds) / double(fps);
        const CFTimeInterval now = CACurrentMediaTime();
        const CFTimeInterval frameTime = impl.lastPresentTime > 0.0 ? now - impl.lastPresentTime : 0.0;
        impl.lastPresentTime = now;
        if (impl.presentFollowup && frameTime > interval * 2.2)
        {
            const NSInteger gameHolds = std::max<NSInteger>(holds * 2, NSInteger(llround(frameTime * double(fps))));
            interval = double(std::max<NSInteger>(1, gameHolds / 2)) / double(fps);
        }
        nvrhi::ITexture* followup = nullptr;
        id<CAMetalDrawable> followDrawable = nil;
        {
            std::lock_guard<std::mutex> lock(impl.queueMutex);
            Impl::Frame& frame = impl.frames[impl.currentFrame];
            // Framegen queues two presents per game frame; without vsync the second can replace the first.
            impl.layer.displaySyncEnabled = vsync || impl.presentFollowup;
            impl.layer.allowsNextDrawableTimeout = impl.presentFollowup ? NO : YES;
            frame.completion = [impl.queue commandBuffer];
            if (!frame.completion) {
                impl.fail("Unable to allocate the native Metal presentation command buffer.");
                return;
            }
            frame.completion.label = @"OpenXRay Metal present";
            followup = impl.presentFollowup;
            impl.presentFollowup = nullptr;
            if (followup) {
                followDrawable = [impl.layer nextDrawable];
                [frame.completion presentDrawable:frame.drawable afterMinimumDuration:interval];
            } else {
                [frame.completion presentDrawable:frame.drawable];
            }
            [frame.completion commit];
            impl.readyToPresent = false;
            impl.currentFrame = (impl.currentFrame + 1) % GetBackBufferCount();
        }

        if (followup && impl.state.load() != DeviceState::Lost) {
            // Apple's present helper delays the real frame by half a game frame so the two presents are not queued together.
            [NSThread sleepForTimeInterval:interval * 0.5];
            std::lock_guard<std::mutex> lock(impl.queueMutex);
            // Extra present uses its own drawable; frame slots stay reserved for game frames.
            id<CAMetalDrawable> drawable = followDrawable;
            id<MTLTexture> source = (__bridge id<MTLTexture>)followup->getNativeObject(nvrhi::ObjectTypes::MTL3_Texture).pointer;
            id<MTLTexture> dest = drawable.texture;
            if (drawable && source && dest && source.width == dest.width && source.height == dest.height) {
                impl.followupCompletion = [impl.queue commandBuffer];
                if (impl.followupCompletion) {
                    impl.followupCompletion.label = @"OpenXRay Metal framegen present";
                    id<MTLBlitCommandEncoder> blit = [impl.followupCompletion blitCommandEncoder];
                    [blit copyFromTexture:source toTexture:dest];
                    [blit endEncoding];
                    [impl.followupCompletion presentDrawable:drawable afterMinimumDuration:interval];
                    [impl.followupCompletion commit];
                }
            }
            impl.collect();
        } else {
            std::lock_guard<std::mutex> lock(impl.queueMutex);
            impl.collect();
        }
    }
}

nvrhi::ITexture* MetalBackend::GetBackBuffer() {
    const Impl& impl = *m_impl;
    return (impl.inFrame || impl.readyToPresent) && impl.state.load() != DeviceState::Lost ?
        impl.frames[impl.currentFrame].texture.Get() : nullptr;
}

u32 MetalBackend::GetCurrentBackBufferIndex() const { return m_impl->currentFrame; }
std::pair<u32, u32> MetalBackend::GetBackBufferSize() const { return {m_impl->width, m_impl->height}; }

void MetalBackend::ResizeSwapChain(u32, u32) {
    @autoreleasepool {
        Impl& impl = *m_impl;
        if (!impl.initialized || impl.state.load() == DeviceState::Lost || impl.inFrame || impl.readyToPresent)
            return;
        impl.updateDrawableSize();
    }
}

bool MetalBackend::SetHDROutput(bool enabled) {
    @autoreleasepool {
        Impl& impl = *m_impl;
        if (enabled == impl.hdrOutput)
            return true;
        if (!impl.initialized || impl.inFrame || impl.readyToPresent || impl.state.load() == DeviceState::Lost)
            return false;
        if (enabled && impl.headroom(true) <= 1.0f)
            return false;
        WaitForIdle();
        for (Impl::Frame& frame : impl.frames) {
            frame.texture = nullptr;
            frame.drawable = nil;
        }
        impl.hdrOutput = enabled;
        impl.configureOutput();
        return true;
    }
}

IRenderBackend::DisplayOutput MetalBackend::GetDisplayOutput() const {
    @autoreleasepool {
        const Impl& impl = *m_impl;
        DisplayOutput output;
        output.hdr = impl.hdrOutput;
        if (impl.hdrOutput)
            output.headroom = impl.headroom(false);
        if (impl.window) {
            output.sdrWhiteLevel = SDL_GetFloatProperty(
                SDL_GetWindowProperties(impl.window), SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT, 1.0f);
        }
        return output;
    }
}

nvrhi::ICommandList* MetalBackend::CreateCommandList() {
    @autoreleasepool {
        Impl& impl = *m_impl;
        if (!impl.initialized || impl.state.load() == DeviceState::Lost)
            return nullptr;
        nvrhi::CommandListParameters params;
        params.enableImmediateExecution = false;
        auto commands = impl.device->createCommandList(params);
        if (!commands)
            impl.fail("Unable to create an additional deferred Metal command list.");
        return commands.Detach();
    }
}

void MetalBackend::ExecuteCommandList(nvrhi::ICommandList* commandList) {
    ExecuteCommandLists(&commandList, 1);
}

void MetalBackend::ExecuteCommandLists(nvrhi::ICommandList* const* commandLists, u32 count) {
    @autoreleasepool {
        Impl& impl = *m_impl;
        if (!impl.initialized || impl.state.load() == DeviceState::Lost || !count)
            return;
        std::lock_guard<std::mutex> lock(impl.queueMutex);
        const u64 ticket = impl.completion.RegisterTicket(nvrhi::CommandQueue::Graphics);
        auto& submitted = impl.frames[impl.currentFrame].submitted;
        const size_t first = submitted.size();
        for (u32 i = 0; i < count; ++i)
        {
            if (auto native = impl.nativeCommands(commandLists[i]))
                submitted.push_back({native, nvrhi::CommandQueue::Graphics, ticket});
        }
        if (!impl.device->executeCommandLists(commandLists, count)) {
            impl.completion.CancelTicket(ticket);
            submitted.resize(first);
            impl.fail("NVRHI rejected the ordered Metal command list batch.");
            return;
        }
        impl.completion.ArmTicket(ticket);
    }
}

u64 MetalBackend::OpenSubmissionLease() { return m_impl->completion.OpenLease(); }
void MetalBackend::CloseSubmissionLease(u64 lease) { m_impl->completion.CloseLease(lease); }

IRenderBackend::SubmissionLeaseState MetalBackend::PollSubmissionLease(u64 lease)
{
    Impl& impl = *m_impl;
    const auto state = impl.completion.PollLease(lease);
    if (state != SubmissionLeaseState::Complete)
        return state;
    std::lock_guard<std::mutex> lock(impl.queueMutex);
    for (const auto& frame : impl.frames)
    {
        for (const auto& submitted : frame.submitted)
            impl.checkCompletion(submitted.commands, false);
    }
    return impl.completion.PollLease(lease);
}

bool MetalBackend::IsSubmissionLeaseSubmitted(u64 lease) const
{
    return m_impl->completion.IsLeaseSubmitted(lease);
}

void MetalBackend::ReleaseSubmissionLease(u64 lease) { m_impl->completion.ReleaseLease(lease); }
u32 MetalBackend::GetPendingSubmissionCount() const { return m_impl->completion.PendingTicketCount(); }

bool MetalBackend::HasAsyncCompute() const { return m_impl->asyncCompute && m_impl->computeQueue != nil; }
u32 MetalBackend::LastGraphicsToken() const { return m_impl->tokens.last[u32(nvrhi::CommandQueue::Graphics)]; }
u32 MetalBackend::LastComputeToken() const { return m_impl->tokens.last[u32(nvrhi::CommandQueue::Compute)]; }
void MetalBackend::AddGraphicsWait(u32 token) { m_impl->graphicsWaits.Add(token); }

nvrhi::ICommandList* MetalBackend::AcquireComputeCommandList() {
    Impl& impl = *m_impl;
    R_ASSERT2(impl.inFrame && HasAsyncCompute(), "compute command lists are only available inside a frame with async compute");
    return impl.acquire(impl.frames[impl.currentFrame].compute, nvrhi::CommandQueue::Compute);
}

u32 MetalBackend::SubmitCompute(nvrhi::ICommandList* commandList, const u32* waitTokens, u32 numWaitTokens) {
    @autoreleasepool {
        Impl& impl = *m_impl;
        R_ASSERT2(impl.inFrame && HasAsyncCompute() && commandList, "SubmitCompute requires an in-frame compute command list");
        SubmitWaitList waits;
        for (u32 i = 0; i < numWaitTokens; ++i)
            waits.Add(waitTokens[i]);
        std::lock_guard<std::mutex> lock(impl.queueMutex);
        return impl.submit(commandList, nvrhi::CommandQueue::Compute, waits);
    }
}

u32 MetalBackend::SplitGraphics() {
    @autoreleasepool {
        Impl& impl = *m_impl;
        R_ASSERT2(impl.inFrame, "SplitGraphics requires an open frame");
        impl.currentGraphics->close();
        u32 token;
        {
            std::lock_guard<std::mutex> lock(impl.queueMutex);
            token = impl.submit(impl.currentGraphics, nvrhi::CommandQueue::Graphics, impl.graphicsWaits);
            impl.graphicsWaits.Clear();
        }
        impl.currentGraphics = impl.acquire(impl.frames[impl.currentFrame].graphics, nvrhi::CommandQueue::Graphics);
        if (impl.currentGraphics)
            impl.currentGraphics->open();
        return token;
    }
}

bool MetalBackend::GetQueueTimings(QueueTimings& out) const {
    if (!HasAsyncCompute())
        return false;
    out = m_impl->queueTimings;
    return true;
}

void MetalBackend::UploadBufferData(nvrhi::IBuffer* buffer, const void* data, size_t size, u64 offset) {
    @autoreleasepool {
        Impl& impl = *m_impl;
        if (!impl.initialized || impl.state.load() == DeviceState::Lost || !buffer || !data || !size)
            return;
        if (impl.inFrame) {
            impl.currentGraphics->writeBuffer(buffer, data, size, offset);
            return;
        }
        std::lock_guard<std::mutex> lock(impl.queueMutex);
        if (!impl.checkCompletion(impl.uploadCompletion, true))
            return;
        impl.uploadCompletion = nil;
        impl.device->runGarbageCollection();
        if (impl.state.load() == DeviceState::Lost)
            return;
        impl.uploads->open();
        if (impl.state.load() == DeviceState::Lost)
            return;
        impl.uploads->writeBuffer(buffer, data, size, offset);
        impl.uploads->close();
        if (impl.state.load() == DeviceState::Lost)
            return;
        id<MTLCommandBuffer> commands = impl.nativeCommands(impl.uploads);
        if (!commands) {
            impl.fail("The Metal upload command list has no native command buffer.");
            return;
        }
        const u64 ticket = impl.completion.RegisterTicket(nvrhi::CommandQueue::Graphics);
        if (!impl.device->executeCommandList(impl.uploads)) {
            impl.completion.CancelTicket(ticket);
            impl.fail("NVRHI rejected the Metal buffer upload.");
            return;
        }
        impl.completion.ArmTicket(ticket);
        impl.uploadCompletion = commands;
    }
}

const IRenderBackend::Capabilities& MetalBackend::GetCapabilities() const { return m_impl->capabilities; }
IRenderBackend::Capabilities& MetalBackend::GetMutableCapabilities() { return m_impl->capabilities; }

void MetalBackend::UpdateCapabilities() {
    Impl& impl = *m_impl;
    if (!impl.device)
        return;
    Capabilities& caps = impl.capabilities;
    caps = {};
    caps.meshShaders = impl.device->queryFeatureSupport(nvrhi::Feature::Meshlets);
    caps.meshShaderMaxGroups = caps.meshShaders ? (1u << 20) : 0u;
    caps.rayTracing = impl.device->queryFeatureSupport(nvrhi::Feature::RayTracingAccelStruct)
        && impl.device->queryFeatureSupport(nvrhi::Feature::RayQuery);
    if (@available(macOS 13.0, *))
    {
        caps.rayTracingUpdates = caps.rayTracing && impl.nativeDevice != nil;
    }
    caps.rayTracingCompaction = caps.rayTracing && impl.device->queryFeatureSupport(nvrhi::Feature::RayTracingCompaction);
    caps.variableRateShading = impl.device->queryFeatureSupport(nvrhi::Feature::VariableRateShading);
    caps.bindlessTextures = impl.bindless.GetTable() != nullptr;
    caps.maxBindlessResources = caps.bindlessTextures ? Impl::MaxBindlessTextures : 0;
    caps.shaderModel = 66;
    caps.geometry.dwRegisters = 256;
    caps.geometry.dwInstructions = 65535;
    caps.geometry.dwClipPlanes = 6;
    caps.geometry.dwVertexCache = 24;
    caps.geometry.bVTF = true;
    caps.raster.dwRegisters = 256;
    caps.raster.dwInstructions = 65535;
    caps.raster.dwStages = 16;
    caps.raster.dwMRT_count = 8;
    caps.raster.b_MRT_mixdepth = true;
    caps.raster_major = 6;
    caps.raster_minor = 6;
    caps.raster_profile = "ps_6_6";
    caps.geometry_major = 6;
    caps.geometry_minor = 6;
    caps.geometry_profile = "vs_6_6";
    caps.iGPUNum = 1;
    caps.hasStencil = true;
    caps.hasScissor = true;
    caps.hasFixedPipeline = false;
    caps.useCombinedSamplers = false;
}

u32 MetalBackend::RegisterBindlessTexture(nvrhi::ITexture* texture)
{
    @autoreleasepool
    {
        return m_impl->bindless.Register(texture);
    }
}

void MetalBackend::UnregisterBindlessTexture(u32 index)
{
    ReleaseBindlessTextures(&index, 1);
}

nvrhi::ITexture* MetalBackend::GetBindlessTexture(u32 index)
{
    return m_impl->bindless.Get(index);
}

bool MetalBackend::RetainBindlessTextures(const u32* indices, u32 count)
{
    return m_impl->bindless.Retain(indices, count);
}

void MetalBackend::ReleaseBindlessTextures(const u32* indices, u32 count)
{
    @autoreleasepool
    {
        m_impl->bindless.Release(indices, count, m_impl->inFrame);
    }
}

nvrhi::IBindingLayout* MetalBackend::GetBindlessLayout() const { return m_impl->bindless.GetLayout(); }
nvrhi::IDescriptorTable* MetalBackend::GetBindlessDescriptorTable() const { return m_impl->bindless.GetTable(); }

void MetalBackend::BeginDebugEvent(pcstr name) {
    if (m_impl->inFrame && name) {
        GetCommandList()->beginMarker(name);
        ++m_impl->debugDepth;
    }
}

void MetalBackend::EndDebugEvent() {
    if (m_impl->inFrame && m_impl->debugDepth) {
        GetCommandList()->endMarker();
        --m_impl->debugDepth;
    }
}

void MetalBackend::SetMarker(pcstr name) {
    if (m_impl->inFrame && name) {
        GetCommandList()->beginMarker(name);
        GetCommandList()->endMarker();
    }
}

IRenderBackend* CreateMetalBackend(SDL_Window* window, u32 width, u32 height, bool enableValidation) {
    auto* backend = xr_new<MetalBackend>();
    if (backend->Initialize(window, width, height, enableValidation))
        return backend;
    xr_delete(backend);
    return nullptr;
}
