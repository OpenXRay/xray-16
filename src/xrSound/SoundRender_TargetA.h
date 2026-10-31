#pragma once

#include "SoundRender_Target.h"
#include "SoundRender_CoreA.h"

#include "xrCommon/xr_deque.h"

class CSoundRender_TargetA : public CSoundRender_Target
{
    using inherited = CSoundRender_Target;

    // OpenAL
    ALuint pSource{};
    // Apple's OpenAL blocks in alBufferData (usleep, then AL_INVALID_OPERATION) while its
    // mixer still holds a buffer that was just unqueued or detached, so buffers are
    // recycled through a FIFO: the one refilled is always the one released longest ago
    static constexpr u32 buffers_count = sdef_target_count_submit * 3;
    ALuint pBuffers[buffers_count]{};
    xr_deque<ALuint> freeBuffers;
    xr_deque<ALuint> queuedBuffers;
    ALuint dataFormat;
    ALsizei sampleRate;

    float cache_gain{};
    float cache_pitch{ 1.0f };

    void submit_buffer(ALuint BufferID) const;
    void queue_free_buffer();
    void queue_all_buffers();
    void release_queued_buffers();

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
