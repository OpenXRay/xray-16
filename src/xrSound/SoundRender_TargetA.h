#pragma once

#include "SoundRender_Target.h"
#include "SoundRender_CoreA.h"

#include "xrCommon/xr_deque.h"
#include "xrCommon/xr_vector.h"

class CSoundRender_TargetA : public CSoundRender_Target
{
    using inherited = CSoundRender_Target;

    // OpenAL
    ALuint pSource{};
    // Apple's OpenAL blocks in alBufferData (usleep, then AL_INVALID_OPERATION) while its
    // mixer still holds a buffer that was just unqueued or detached. Released buffers wait
    // in a FIFO for a while before refill, the pool grows when all of them are too fresh
    // (e.g. rapid gunfire restarting the sound)
    static constexpr u32 buffers_initial = sdef_target_count_submit * 3;
    static constexpr u32 buffers_max = sdef_target_count_submit * 16;
    static constexpr u32 buffer_reuse_delay_ms = 500;

    struct FreeBuffer
    {
        ALuint id;
        u32 released_ms;
    };
    xr_vector<ALuint> allBuffers;
    xr_deque<FreeBuffer> freeBuffers;
    xr_deque<ALuint> queuedBuffers;
    xr_vector<u8> pendingAudio; // the emitter advances on obtain_block(); retain rejected PCM for the retry
    u32 reuseDelayMs{};
    bool needsDetach{};
    ALuint dataFormat;
    ALsizei sampleRate;

    float cache_gain{};
    float cache_pitch{ 1.0f };

    static u32 now_ms();
    void release_buffer(ALuint buffer);
    ALuint acquire_buffer();
    bool queue_free_buffer();
    void queue_all_buffers();
    bool detach_buffers();

public:
    CSoundRender_TargetA();

    bool _initialize() override;
    void _destroy() override;
    void _restart() override;

    void start(CSoundRender_Emitter* E) override;
    void render() override;
    void rewind() override;
    void stop() override;
    void update() override;
    void fill_parameters() override;
};
