#include "stdafx.h"

#include <cstring>

#include "SoundRender_TargetA.h"
#include "SoundRender_Emitter.h"
#include "SoundRender_Source.h"

namespace
{
bool check_al(pcstr operation)
{
    const ALenum error = alGetError();
    if (error == AL_NO_ERROR)
        return true;
    Msg("! OpenAL: %s failed (0x%x)", operation, error);
    return false;
}
}

CSoundRender_TargetA::CSoundRender_TargetA()
{
}

bool CSoundRender_TargetA::_initialize()
{
    check_al("previous operation");
    reuseDelayMs = 0;
#ifdef XR_PLATFORM_APPLE
    // Do not impose the legacy Apple backend workaround on OpenAL Soft.
    const auto* renderer = alGetString(AL_RENDERER);
    if (renderer && !std::strstr(renderer, "OpenAL Soft"))
        reuseDelayMs = buffer_reuse_delay_ms;
#endif
    allBuffers.resize(reuseDelayMs ? buffers_initial : sdef_target_count_submit);
    alGenBuffers(static_cast<ALsizei>(allBuffers.size()), allBuffers.data());
    if (!check_al("generate streaming buffers"))
    {
        allBuffers.clear();
        return false;
    }
    freeBuffers.clear();
    for (const ALuint buffer : allBuffers)
        freeBuffers.push_back({ buffer, now_ms() - reuseDelayMs });
    queuedBuffers.clear();
    alGenSources(1, &pSource);
    const ALenum error = alGetError();
    if (AL_NO_ERROR == error)
    {
        A_CHK(alSourcei(pSource, AL_LOOPING, AL_FALSE));
        A_CHK(alSourcef(pSource, AL_MIN_GAIN, 0.f));
        A_CHK(alSourcef(pSource, AL_MAX_GAIN, 1.f));
        A_CHK(alSourcef(pSource, AL_GAIN, cache_gain));
        A_CHK(alSourcef(pSource, AL_PITCH, cache_pitch));
        return true;
    }
    Msg("! sound: OpenAL: Can't create source. Error: %s.", static_cast<pcstr>(alGetString(error)));
    return false;
}

void CSoundRender_TargetA::_destroy()
{
    // clean up target
    if (alIsSource(pSource))
        alDeleteSources(1, &pSource);
    if (!allBuffers.empty())
        A_CHK(alDeleteBuffers(static_cast<ALsizei>(allBuffers.size()), allBuffers.data()));
    allBuffers.clear();
    freeBuffers.clear();
    queuedBuffers.clear();
    pendingAudio.clear();
    needsDetach = false;
    pSource = 0;
}

void CSoundRender_TargetA::_restart()
{
    _destroy();
    _initialize();
}

void CSoundRender_TargetA::start(CSoundRender_Emitter* E)
{
    inherited::start(E);

    const auto& info = m_pEmitter->source()->data_info();
    const bool mono = info.channels == 1;

    if (info.format == SoundFormat::Float32)
        dataFormat = mono ? AL_FORMAT_MONO_FLOAT32 : AL_FORMAT_STEREO_FLOAT32;
    else
        dataFormat = mono ? AL_FORMAT_MONO16 : AL_FORMAT_STEREO16;

    sampleRate = info.samplesPerSec;
}

void CSoundRender_TargetA::render()
{
    inherited::render();

    if (needsDetach && !detach_buffers())
        return;
    queue_all_buffers();
    if (!queuedBuffers.empty())
        A_CHK(alSourcePlay(pSource));
}

void CSoundRender_TargetA::stop()
{
    if (rendering)
    {
        detach_buffers();
        A_CHK(alSourcei(pSource, AL_SOURCE_RELATIVE, TRUE));
    }
    inherited::stop();
}

void CSoundRender_TargetA::rewind()
{
    inherited::rewind();

    if (!detach_buffers())
        return;

    queue_all_buffers();
    if (!queuedBuffers.empty())
        A_CHK(alSourcePlay(pSource));
}

void CSoundRender_TargetA::update()
{
    inherited::update();

    ALint processed, state;
    ALenum error;

    /* Get relevant source info */
    if (needsDetach && !detach_buffers())
        return;
    check_al("previous operation");
    alGetSourcei(pSource, AL_SOURCE_STATE, &state);
    alGetSourcei(pSource, AL_BUFFERS_PROCESSED, &processed);
    if ((error = alGetError()) != AL_NO_ERROR)
    {
        Msg("! %s:: source state check failed (0x%x)", __FUNCTION__, error);
        return;
    }

    while (processed > 0)
    {
        ALuint BufferID = 0;
        alSourceUnqueueBuffers(pSource, 1, &BufferID);
        // Apple's OpenAL may report a buffer as processed before it lets it go (AL_INVALID_OPERATION):
        // keep it queued and retry on the next update, BufferID is garbage here
        if (!check_al("unqueue streaming buffer") || !BufferID)
        {
            // A stopped source would replay the old queue if started before unqueue succeeds.
            return;
        }
        const auto it = std::find(queuedBuffers.begin(), queuedBuffers.end(), BufferID);
        if (it == queuedBuffers.end())
        {
            Msg("! OpenAL: unqueued an untracked streaming buffer (%u)", BufferID);
            break;
        }
        queuedBuffers.erase(it);
        release_buffer(BufferID);
        processed--;
    }

    // Refill the queue, also catching up on buffers that failed to fill earlier
    queue_all_buffers();

    /* Make sure the source hasn't underrun */
    if (state != AL_PLAYING && state != AL_PAUSED)
    {
        ALint queued;

        /* If no buffers are queued, playback is finished */
        alGetSourcei(pSource, AL_BUFFERS_QUEUED, &queued);
        if (queued == 0)
            return;

        alSourcePlay(pSource);
        if ((error = alGetError()) != AL_NO_ERROR)
        {
            Msg("! %s:: restarting playback failed (0x%x)", __FUNCTION__, error);
            return;
        }
    }
}

void CSoundRender_TargetA::fill_parameters()
{
    R_ASSERT1_CURE(m_pEmitter, { return; });
    inherited::fill_parameters();

    // 3D params
    const auto& src = m_pEmitter->p_source;
    const auto& pos = src.position;

    A_CHK(alSourcef (pSource, AL_REFERENCE_DISTANCE, src.min_distance));
    A_CHK(alSourcef (pSource, AL_MAX_DISTANCE,       src.max_distance));
    A_CHK(alSource3f(pSource, AL_POSITION,           pos.x, pos.y, -pos.z));
    A_CHK(alSourcei (pSource, AL_SOURCE_RELATIVE,    m_pEmitter->b2D));
    A_CHK(alSourcef (pSource, AL_ROLLOFF_FACTOR,     psSoundRolloff));

    float _gain = m_pEmitter->smooth_volume;
    clamp(_gain, EPS_S, 1.f);
    if (!fsimilar(_gain, cache_gain, 0.01f))
    {
        cache_gain = _gain;
        A_CHK(alSourcef(pSource, AL_GAIN, _gain));
    }

    float _pitch = src.freq;
    if (!m_pEmitter->bIgnoringTimeFactor)
        _pitch *= psSoundTimeFactor; //--#SM+#-- Correct sound "speed" by time factor
    clamp(_pitch, EPS_L, 100.f); //--#SM+#-- Increase sound frequency (speed) limit

    if (!fsimilar(_pitch, cache_pitch))
    {
        cache_pitch = _pitch;
        A_CHK(alSourcef(pSource, AL_PITCH, _pitch));
    }
}

u32 CSoundRender_TargetA::now_ms() { return SoundRender->TimerPersistent.GetElapsed_ms(); }

void CSoundRender_TargetA::release_buffer(ALuint buffer) { freeBuffers.push_back({ buffer, now_ms() }); }

ALuint CSoundRender_TargetA::acquire_buffer()
{
    const bool can_grow = reuseDelayMs != 0 && allBuffers.size() < buffers_max;
    if (!freeBuffers.empty() && now_ms() - freeBuffers.front().released_ms >= reuseDelayMs)
    {
        const ALuint buffer = freeBuffers.front().id;
        freeBuffers.pop_front();
        return buffer;
    }
    if (!can_grow)
        return 0;

    ALuint buffer = 0;
    alGenBuffers(1, &buffer);
    if (!check_al("grow streaming buffer pool"))
        return 0;
    allBuffers.push_back(buffer);
    return buffer;
}

bool CSoundRender_TargetA::queue_free_buffer()
{
    R_ASSERT1_CURE(m_pEmitter, { return false; });
    const ALuint buffer = acquire_buffer();
    if (!buffer)
        return false;

    const auto [data, size] = pendingAudio.empty()
        ? m_pEmitter->obtain_block()
        : std::make_pair(pendingAudio.data(), pendingAudio.size());
    alBufferData(buffer, dataFormat, data, static_cast<ALsizei>(size), sampleRate);
    bool ok = check_al("fill streaming buffer");
    if (ok)
    {
        alSourceQueueBuffers(pSource, 1, &buffer);
        ok = check_al("queue streaming buffer");
    }
    if (!ok)
    {
        // Never enqueue stale contents or advance the emitter a second time on retry.
        if (pendingAudio.empty() && size)
            pendingAudio.assign(data, data + size);
        release_buffer(buffer);
        return false;
    }
    pendingAudio.clear();
    queuedBuffers.push_back(buffer);
    return true;
}

void CSoundRender_TargetA::queue_all_buffers()
{
    while (queuedBuffers.size() < sdef_target_count_submit && queue_free_buffer()) {}
}

bool CSoundRender_TargetA::detach_buffers()
{
    pendingAudio.clear();
    needsDetach = true;
    check_al("previous operation");
    alSourceStop(pSource);
    if (!check_al("stop streaming source"))
        return false;
    alSourcei(pSource, AL_BUFFER, AL_NONE);
    if (!check_al("detach streaming buffers"))
        return false;

    for (const ALuint buffer : queuedBuffers)
        release_buffer(buffer);
    queuedBuffers.clear();
    needsDetach = false;
    return true;
}
