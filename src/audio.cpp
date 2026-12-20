#include <knot/audio.h>

#include <AL/al.h>
#include <AL/alc.h>
#include <AL/efx.h>

#include <miniaudio.h>

#include <glm/geometric.hpp>

#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace knot {
namespace {

void clearAlErrors() {
    while (alGetError() != AL_NO_ERROR) {
    }
}

std::string describeAlError(const char* operation, ALenum error) {
    return std::string("OpenAL: ") + operation + " failed (error " + std::to_string(error) + ")";
}

std::string describeAlcError(const char* operation, ALCdevice* device) {
    return std::string("OpenAL: ") + operation + " failed (error " + std::to_string(alcGetError(device)) + ")";
}

std::string describeMiniaudioError(const char* operation, ma_result result) {
    return std::string("miniaudio: ") + operation + ": " + ma_result_description(result);
}

bool isFinite(const glm::vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool isValid(const AudioEnvironment& environment) {
    const auto inRange = [](float value, float minimum, float maximum) { return std::isfinite(value) && value >= minimum && value <= maximum; };

    return inRange(environment.density, 0.0f, 1.0f) && inRange(environment.diffusion, 0.0f, 1.0f) && inRange(environment.gain, 0.0f, 1.0f) &&
           inRange(environment.gainHF, 0.0f, 1.0f) && inRange(environment.decayTime, 0.1f, 20.0f) && inRange(environment.decayHFRatio, 0.1f, 2.0f) &&
           inRange(environment.reflectionsGain, 0.0f, 3.16f) && inRange(environment.reflectionsDelay, 0.0f, 0.3f) &&
           inRange(environment.lateReverbGain, 0.0f, 10.0f) && inRange(environment.lateReverbDelay, 0.0f, 0.1f) &&
           inRange(environment.airAbsorptionGainHF, 0.892f, 1.0f) && inRange(environment.roomRolloffFactor, 0.0f, 10.0f);
}

} // namespace

struct Audio::Impl {
    struct Clip {
        ALuint stereoBuffer = 0;
        ALuint monoBuffer = 0;
    };

    struct Playback {
        ALuint source = 0;
        bool loop = false;
        bool spatialized = false;
    };

    using PlaybackGroup = std::unordered_multimap<std::string, std::unique_ptr<Playback>>;

    LPALGENEFFECTS genEffects = nullptr;
    LPALDELETEEFFECTS deleteEffects = nullptr;
    LPALEFFECTI effectI = nullptr;
    LPALEFFECTF effectF = nullptr;
    LPALGENAUXILIARYEFFECTSLOTS genEffectSlots = nullptr;
    LPALDELETEAUXILIARYEFFECTSLOTS deleteEffectSlots = nullptr;
    LPALAUXILIARYEFFECTSLOTI effectSlotI = nullptr;

    ALCdevice* device = nullptr;
    ALCcontext* context = nullptr;
    bool initialized = false;
    bool efxAvailable = false;
    ALuint effect = 0;
    ALuint effectSlot = 0;
    AudioEnvironment environment;
    std::unordered_map<std::string, Clip> clips;
    std::unordered_map<std::string, PlaybackGroup> groups;

    VoidResult play(const std::string& name, const std::string& groupName, const glm::vec3* position, float volume, float pitch, bool loop,
                    float referenceDistance, float rolloff, float maxDistance) {
        const auto clip = clips.find(name);
        if (clip == clips.end()) {
            return std::unexpected(make_error(ErrorCode::NotFound, "Audio clip is not loaded: " + name));
        }

        auto playback = std::make_unique<Playback>();
        clearAlErrors();
        alGenSources(1, &playback->source);
        ALenum error = alGetError();
        if (error != AL_NO_ERROR || playback->source == 0) {
            const std::string message =
                error != AL_NO_ERROR ? describeAlError("source creation", error) : "OpenAL: source creation returned an invalid handle";
            releasePlayback(*playback);
            return std::unexpected(make_error(ErrorCode::OpenALError, message));
        }

        const bool spatialized = position != nullptr;
        alSourcei(playback->source, AL_BUFFER, static_cast<ALint>(spatialized ? clip->second.monoBuffer : clip->second.stereoBuffer));
        alSourcei(playback->source, AL_SOURCE_RELATIVE, spatialized ? AL_FALSE : AL_TRUE);
        alSourcef(playback->source, AL_ROLLOFF_FACTOR, spatialized ? rolloff : 0.0f);
        alSourcef(playback->source, AL_REFERENCE_DISTANCE, referenceDistance);
        alSourcef(playback->source, AL_MAX_DISTANCE, maxDistance);
        alSourcef(playback->source, AL_GAIN, volume);
        alSourcef(playback->source, AL_PITCH, pitch);
        alSourcei(playback->source, AL_LOOPING, loop ? AL_TRUE : AL_FALSE);
        if (position != nullptr) {
            alSource3f(playback->source, AL_POSITION, position->x, position->y, position->z);
        }
        if (environment.reverbEnabled && effectSlot != 0) {
            alSource3i(playback->source, AL_AUXILIARY_SEND_FILTER, static_cast<ALint>(effectSlot), 0, AL_FILTER_NULL);
        }
        alSourcePlay(playback->source);
        error = alGetError();
        if (error != AL_NO_ERROR) {
            const std::string message = describeAlError("source playback", error);
            releasePlayback(*playback);
            return std::unexpected(make_error(ErrorCode::OpenALError, message));
        }

        playback->loop = loop;
        playback->spatialized = spatialized;
        groups[groupName].emplace(name, std::move(playback));
        return {};
    }

    void releasePlayback(Playback& playback) {
        if (playback.source == 0) {
            return;
        }

        clearAlErrors();
        alSourceStop(playback.source);
        alDeleteSources(1, &playback.source);
        clearAlErrors();
        playback.source = 0;
    }

    void initializeEfx() {
        if (alcIsExtensionPresent(device, ALC_EXT_EFX_NAME) != ALC_TRUE) {
            return;
        }

        genEffects = reinterpret_cast<LPALGENEFFECTS>(alGetProcAddress("alGenEffects"));
        deleteEffects = reinterpret_cast<LPALDELETEEFFECTS>(alGetProcAddress("alDeleteEffects"));
        effectI = reinterpret_cast<LPALEFFECTI>(alGetProcAddress("alEffecti"));
        effectF = reinterpret_cast<LPALEFFECTF>(alGetProcAddress("alEffectf"));
        genEffectSlots = reinterpret_cast<LPALGENAUXILIARYEFFECTSLOTS>(alGetProcAddress("alGenAuxiliaryEffectSlots"));
        deleteEffectSlots = reinterpret_cast<LPALDELETEAUXILIARYEFFECTSLOTS>(alGetProcAddress("alDeleteAuxiliaryEffectSlots"));
        effectSlotI = reinterpret_cast<LPALAUXILIARYEFFECTSLOTI>(alGetProcAddress("alAuxiliaryEffectSloti"));

        if (genEffects == nullptr || deleteEffects == nullptr || effectI == nullptr || effectF == nullptr || genEffectSlots == nullptr ||
            deleteEffectSlots == nullptr || effectSlotI == nullptr) {
            return;
        }

        clearAlErrors();
        genEffectSlots(1, &effectSlot);
        const ALenum error = alGetError();
        if (error != AL_NO_ERROR || effectSlot == 0) {
            effectSlot = 0;
            return;
        }
        efxAvailable = true;
    }

    void shutdownEfx() {
        if (effectSlot != 0 && deleteEffectSlots != nullptr) {
            clearAlErrors();
            deleteEffectSlots(1, &effectSlot);
            clearAlErrors();
        }
        if (effect != 0 && deleteEffects != nullptr) {
            clearAlErrors();
            deleteEffects(1, &effect);
            clearAlErrors();
        }
        effectSlot = 0;
        effect = 0;
        efxAvailable = false;
        genEffects = nullptr;
        deleteEffects = nullptr;
        effectI = nullptr;
        effectF = nullptr;
        genEffectSlots = nullptr;
        deleteEffectSlots = nullptr;
        effectSlotI = nullptr;
    }

    VoidResult applyEnvironment(const AudioEnvironment& value) {
        if (!efxAvailable) {
            return std::unexpected(make_error(ErrorCode::NotInitialized, "OpenAL EFX is unavailable"));
        }

        ALuint newEffect = 0;
        if (value.reverbEnabled) {
            clearAlErrors();
            genEffects(1, &newEffect);
            ALenum error = alGetError();
            if (error != AL_NO_ERROR || newEffect == 0) {
                if (newEffect != 0) {
                    deleteEffects(1, &newEffect);
                }
                const std::string message = error != AL_NO_ERROR ? describeAlError("reverb effect creation", error)
                                                                 : "OpenAL: reverb effect creation returned an invalid handle";
                return std::unexpected(make_error(ErrorCode::OpenALError, message));
            }

            effectI(newEffect, AL_EFFECT_TYPE, AL_EFFECT_REVERB);
            effectF(newEffect, AL_REVERB_DENSITY, value.density);
            effectF(newEffect, AL_REVERB_DIFFUSION, value.diffusion);
            effectF(newEffect, AL_REVERB_GAIN, value.gain);
            effectF(newEffect, AL_REVERB_GAINHF, value.gainHF);
            effectF(newEffect, AL_REVERB_DECAY_TIME, value.decayTime);
            effectF(newEffect, AL_REVERB_DECAY_HFRATIO, value.decayHFRatio);
            effectF(newEffect, AL_REVERB_REFLECTIONS_GAIN, value.reflectionsGain);
            effectF(newEffect, AL_REVERB_REFLECTIONS_DELAY, value.reflectionsDelay);
            effectF(newEffect, AL_REVERB_LATE_REVERB_GAIN, value.lateReverbGain);
            effectF(newEffect, AL_REVERB_LATE_REVERB_DELAY, value.lateReverbDelay);
            effectF(newEffect, AL_REVERB_AIR_ABSORPTION_GAINHF, value.airAbsorptionGainHF);
            effectF(newEffect, AL_REVERB_ROOM_ROLLOFF_FACTOR, value.roomRolloffFactor);
            effectI(newEffect, AL_REVERB_DECAY_HFLIMIT, value.decayHFLimit ? AL_TRUE : AL_FALSE);
            error = alGetError();
            if (error != AL_NO_ERROR) {
                deleteEffects(1, &newEffect);
                return std::unexpected(make_error(ErrorCode::OpenALError, describeAlError("reverb parameter setup", error)));
            }
        }

        if (value.reverbEnabled) {
            clearAlErrors();
            for (auto& group : groups) {
                for (auto& playback : group.second) {
                    alSource3i(playback.second->source, AL_AUXILIARY_SEND_FILTER, static_cast<ALint>(effectSlot), 0, AL_FILTER_NULL);
                }
            }
            const ALenum routingError = alGetError();
            if (routingError != AL_NO_ERROR) {
                if (newEffect != 0) {
                    deleteEffects(1, &newEffect);
                }
                return std::unexpected(make_error(ErrorCode::OpenALError, describeAlError("reverb source routing", routingError)));
            }
        }

        clearAlErrors();
        effectSlotI(effectSlot, AL_EFFECTSLOT_EFFECT, static_cast<ALint>(newEffect));
        ALenum error = alGetError();
        if (error != AL_NO_ERROR) {
            if (newEffect != 0) {
                deleteEffects(1, &newEffect);
            }
            return std::unexpected(make_error(ErrorCode::OpenALError, describeAlError("reverb slot update", error)));
        }

        if (effect != 0) {
            clearAlErrors();
            deleteEffects(1, &effect);
            clearAlErrors();
        }
        effect = newEffect;
        environment = value;
        return {};
    }
};

Audio& Audio::get() {
    static Audio instance;
    return instance;
}

Audio& Audio::getInstance() {
    return get();
}

Audio::Audio() : impl(std::make_unique<Impl>()) {
}

Audio::~Audio() {
    shutdown();
}

VoidResult Audio::init() {
    if (impl->initialized) {
        return {};
    }

    impl->device = alcOpenDevice(nullptr);
    if (impl->device == nullptr) {
        return std::unexpected(make_error(ErrorCode::OpenALError, "OpenAL: unable to open the default audio device"));
    }

    impl->context = alcCreateContext(impl->device, nullptr);
    if (impl->context == nullptr) {
        const std::string message = describeAlcError("context creation", impl->device);
        alcCloseDevice(impl->device);
        impl->device = nullptr;
        return std::unexpected(make_error(ErrorCode::OpenALError, message));
    }

    if (alcMakeContextCurrent(impl->context) == ALC_FALSE) {
        const std::string message = describeAlcError("making the context current", impl->device);
        alcDestroyContext(impl->context);
        alcCloseDevice(impl->device);
        impl->context = nullptr;
        impl->device = nullptr;
        return std::unexpected(make_error(ErrorCode::OpenALError, message));
    }

    clearAlErrors();
    alDistanceModel(AL_INVERSE_DISTANCE_CLAMPED);
    const ALenum error = alGetError();
    if (error != AL_NO_ERROR) {
        const std::string message = describeAlError("distance model setup", error);
        alcMakeContextCurrent(nullptr);
        alcDestroyContext(impl->context);
        alcCloseDevice(impl->device);
        impl->context = nullptr;
        impl->device = nullptr;
        return std::unexpected(make_error(ErrorCode::OpenALError, message));
    }

    impl->initialized = true;
    impl->initializeEfx();
    if (impl->environment.reverbEnabled && impl->efxAvailable) {
        // TODO: 자체 로거 도입 시 교체 (추후 로거 도입 예정)
        if (const auto envResult = impl->applyEnvironment(impl->environment); !envResult) {
            std::cerr << "[Warning] Failed to restore EFX reverb environment: " << envResult.error().message << std::endl;
        }
    }
    return {};
}

void Audio::shutdown() {
    clear();

    if (!impl->initialized) {
        return;
    }

    impl->shutdownEfx();
    alcMakeContextCurrent(nullptr);
    alcDestroyContext(impl->context);
    alcCloseDevice(impl->device);
    impl->context = nullptr;
    impl->device = nullptr;
    impl->initialized = false;
}

void Audio::clear() {
    stopAll();

    if (impl->initialized) {
        for (auto& clip : impl->clips) {
            clearAlErrors();
            const ALuint buffers[] = {clip.second.stereoBuffer, clip.second.monoBuffer};
            for (auto& buffer : buffers) {
                if (buffer != 0) {
                    alDeleteBuffers(1, &buffer);
                }
            }
            clearAlErrors();
        }
    }
    impl->clips.clear();
}

bool Audio::isInitialized() const {
    return impl->initialized;
}

VoidResult Audio::load(const std::string& path, const std::string& name) {
    if (!impl->initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Audio is not initialized"));
    }

    if (path.empty() || name.empty()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Audio path and name must not be empty"));
    }

    if (impl->clips.find(name) != impl->clips.end()) {
        return std::unexpected(make_error(ErrorCode::AlreadyExists, "Audio name is already loaded: " + name));
    }

    const ma_decoder_config config = ma_decoder_config_init(ma_format_s16, 2, 0);
    ma_decoder decoder{};
    ma_result result = ma_decoder_init_file(path.c_str(), &config, &decoder);
    if (result != MA_SUCCESS) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, describeMiniaudioError("Audio load failed", result) + ": " + path));
    }

    ma_uint32 channels = 0;
    ma_uint32 sampleRate = 0;
    result = ma_decoder_get_data_format(&decoder, nullptr, &channels, &sampleRate, nullptr, 0);
    if (result != MA_SUCCESS || channels != 2 || sampleRate == 0) {
        const std::string message =
            result != MA_SUCCESS ? describeMiniaudioError("Audio output format lookup failed", result) : "miniaudio: unsupported output format";
        ma_decoder_uninit(&decoder);
        return std::unexpected(make_error(ErrorCode::ParseFailed, message + ": " + path));
    }

    constexpr std::size_t bytesPerFrame = 2 * sizeof(std::int16_t);
    const auto maxBufferBytes = static_cast<std::uint64_t>(std::numeric_limits<ALsizei>::max());
    const std::uint64_t maxFrames = std::min<std::uint64_t>(std::numeric_limits<std::size_t>::max() / bytesPerFrame, maxBufferBytes / bytesPerFrame);
    if (sampleRate > static_cast<ma_uint32>(std::numeric_limits<ALsizei>::max())) {
        ma_decoder_uninit(&decoder);
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Audio sample rate is too large to preload: " + path));
    }

    std::vector<std::int16_t> samples;
    ma_uint64 estimatedFrames = 0;
    if (ma_decoder_get_length_in_pcm_frames(&decoder, &estimatedFrames) == MA_SUCCESS && estimatedFrames > 0) {
        if (estimatedFrames > maxFrames) {
            ma_decoder_uninit(&decoder);
            return std::unexpected(make_error(ErrorCode::InvalidArgument, "Audio file is too large to preload: " + path));
        }
        samples.reserve(static_cast<std::size_t>(estimatedFrames) * 2);
    }

    constexpr ma_uint64 kChunkFrames = 4096;
    std::vector<std::int16_t> chunk(static_cast<std::size_t>(kChunkFrames) * 2);
    ma_uint64 totalFramesRead = 0;

    while (true) {
        ma_uint64 chunkRead = 0;
        result = ma_decoder_read_pcm_frames(&decoder, chunk.data(), kChunkFrames, &chunkRead);
        if (chunkRead > 0) {
            if (chunkRead > maxFrames - totalFramesRead) {
                ma_decoder_uninit(&decoder);
                return std::unexpected(make_error(ErrorCode::InvalidArgument, "Audio file is too large to preload: " + path));
            }
            samples.insert(samples.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(chunkRead * 2));
            totalFramesRead += chunkRead;
        }
        if (result == MA_AT_END || chunkRead == 0) {
            break;
        }
        if (result != MA_SUCCESS) {
            ma_decoder_uninit(&decoder);
            return std::unexpected(make_error(ErrorCode::ParseFailed, describeMiniaudioError("Audio decode failed", result) + ": " + path));
        }
    }

    ma_decoder_uninit(&decoder);

    if (totalFramesRead == 0) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Audio decoder produced no PCM frames: " + path));
    }

    const ma_uint64 framesRead = totalFramesRead;

    std::vector<std::int16_t> monoSamples(static_cast<std::size_t>(framesRead));
    for (std::size_t frame = 0; frame < monoSamples.size(); ++frame) {
        const auto left = static_cast<std::int32_t>(samples[frame * 2]);
        const auto right = static_cast<std::int32_t>(samples[frame * 2 + 1]);
        monoSamples[frame] = static_cast<std::int16_t>((left + right) / 2);
    }

    const auto stereoByteCount = static_cast<ALsizei>(static_cast<std::size_t>(framesRead) * bytesPerFrame);
    const auto monoByteCount = static_cast<ALsizei>(static_cast<std::size_t>(framesRead) * sizeof(std::int16_t));
    ALuint buffers[2]{};
    clearAlErrors();
    alGenBuffers(2, buffers);
    ALenum error = alGetError();
    if (error != AL_NO_ERROR || buffers[0] == 0 || buffers[1] == 0) {
        const std::string message =
            error != AL_NO_ERROR ? describeAlError("buffer creation", error) : "OpenAL: buffer creation returned an invalid handle";
        for (auto& buffer : buffers) {
            if (buffer != 0) {
                alDeleteBuffers(1, &buffer);
            }
        }
        return std::unexpected(make_error(ErrorCode::OpenALError, message));
    }

    clearAlErrors();
    alBufferData(buffers[0], AL_FORMAT_STEREO16, samples.data(), stereoByteCount, static_cast<ALsizei>(sampleRate));
    alBufferData(buffers[1], AL_FORMAT_MONO16, monoSamples.data(), monoByteCount, static_cast<ALsizei>(sampleRate));
    error = alGetError();
    if (error != AL_NO_ERROR) {
        const std::string message = describeAlError("buffer upload", error);
        for (auto& buffer : buffers) {
            if (buffer != 0) {
                alDeleteBuffers(1, &buffer);
            }
        }
        return std::unexpected(make_error(ErrorCode::OpenALError, message));
    }

    impl->clips.emplace(name, Impl::Clip{buffers[0], buffers[1]});
    return {};
}

bool Audio::isLoaded(const std::string& name) const {
    return impl->clips.find(name) != impl->clips.end();
}

VoidResult Audio::play(const std::string& name, const std::string& groupName, float volume, float pitch, bool loop) {
    if (!impl->initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Audio is not initialized"));
    }

    if (name.empty() || groupName.empty() || !std::isfinite(volume) || volume < 0.0f || volume > 1.0f || !std::isfinite(pitch) || pitch <= 0.0f) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid audio playback request"));
    }

    return impl->play(name, groupName, nullptr, volume, pitch, loop, 1.0f, 0.0f, 100.0f);
}

VoidResult Audio::play3D(const std::string& name, const std::string& groupName, const glm::vec3& position, float volume, float pitch, bool loop,
                         float referenceDistance, float rolloff, float maxDistance) {
    if (!impl->initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Audio is not initialized"));
    }

    if (name.empty() || groupName.empty() || !isFinite(position) || !std::isfinite(volume) || volume < 0.0f || volume > 1.0f ||
        !std::isfinite(pitch) || pitch <= 0.0f || !std::isfinite(referenceDistance) || referenceDistance <= 0.0f || !std::isfinite(rolloff) ||
        rolloff < 0.0f || !std::isfinite(maxDistance) || maxDistance < referenceDistance) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid spatial audio playback request"));
    }

    return impl->play(name, groupName, &position, volume, pitch, loop, referenceDistance, rolloff, maxDistance);
}

VoidResult Audio::setListener(const glm::vec3& position, const glm::vec3& forward, const glm::vec3& up) {
    if (!impl->initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Audio is not initialized"));
    }

    const float forwardLength = glm::length(forward);
    const glm::vec3 right = glm::cross(forward, up);
    const float rightLength = glm::length(right);
    if (!isFinite(position) || !isFinite(forward) || !isFinite(up) || forwardLength <= 0.0001f || rightLength <= 0.0001f) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid audio listener pose"));
    }

    const glm::vec3 normalizedForward = forward / forwardLength;
    const glm::vec3 normalizedRight = right / rightLength;
    const glm::vec3 normalizedUp = glm::normalize(glm::cross(normalizedRight, normalizedForward));
    const ALfloat orientation[] = {normalizedForward.x, normalizedForward.y, normalizedForward.z, normalizedUp.x, normalizedUp.y, normalizedUp.z};

    clearAlErrors();
    alListener3f(AL_POSITION, position.x, position.y, position.z);
    alListenerfv(AL_ORIENTATION, orientation);
    const ALenum error = alGetError();
    if (error != AL_NO_ERROR) {
        return std::unexpected(make_error(ErrorCode::OpenALError, describeAlError("listener update", error)));
    }
    return {};
}

VoidResult Audio::setEnvironment(const AudioEnvironment& environment) {
    if (!impl->initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Audio is not initialized"));
    }
    if (!isValid(environment)) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid audio environment parameters"));
    }
    return impl->applyEnvironment(environment);
}

AudioEnvironment Audio::getEnvironment() const {
    return impl->environment;
}

VoidResult Audio::setSourcePosition(const std::string& name, const std::string& groupName, const glm::vec3& position) {
    if (!impl->initialized) {
        return std::unexpected(make_error(ErrorCode::NotInitialized, "Audio is not initialized"));
    }
    if (name.empty() || groupName.empty() || !isFinite(position)) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid spatial audio source position"));
    }

    const auto group = impl->groups.find(groupName);
    if (group == impl->groups.end()) {
        return {};
    }

    clearAlErrors();
    const auto range = group->second.equal_range(name);
    for (auto it = range.first; it != range.second; ++it) {
        if (it->second->spatialized) {
            alSource3f(it->second->source, AL_POSITION, position.x, position.y, position.z);
        }
    }
    const ALenum error = alGetError();
    if (error != AL_NO_ERROR) {
        return std::unexpected(make_error(ErrorCode::OpenALError, describeAlError("source position update", error)));
    }
    return {};
}

void Audio::stop(const std::string& name) {
    if (name.empty()) {
        return;
    }

    for (auto group = impl->groups.begin(); group != impl->groups.end();) {
        const auto range = group->second.equal_range(name);
        for (auto it = range.first; it != range.second; ++it) {
            impl->releasePlayback(*it->second);
        }
        group->second.erase(range.first, range.second);

        if (group->second.empty()) {
            group = impl->groups.erase(group);
        } else {
            ++group;
        }
    }
}

void Audio::stopGroup(const std::string& groupName) {
    const auto group = impl->groups.find(groupName);
    if (group == impl->groups.end()) {
        return;
    }

    for (auto& playback : group->second) {
        impl->releasePlayback(*playback.second);
    }
    impl->groups.erase(group);
}

void Audio::stopInGroup(const std::string& name, const std::string& groupName) {
    const auto group = impl->groups.find(groupName);
    if (group == impl->groups.end()) {
        return;
    }

    const auto range = group->second.equal_range(name);
    if (range.first == range.second) {
        return;
    }

    for (auto it = range.first; it != range.second; ++it) {
        impl->releasePlayback(*it->second);
    }
    group->second.erase(range.first, range.second);
    if (group->second.empty()) {
        impl->groups.erase(group);
    }
}

void Audio::stopAll() {
    for (auto& group : impl->groups) {
        for (auto& playback : group.second) {
            impl->releasePlayback(*playback.second);
        }
    }
    impl->groups.clear();
}

void Audio::update() {
    if (!impl->initialized) {
        return;
    }

    for (auto group = impl->groups.begin(); group != impl->groups.end();) {
        for (auto playback = group->second.begin(); playback != group->second.end();) {
            if (!playback->second->loop) {
                ALint state = AL_INITIAL;
                clearAlErrors();
                alGetSourcei(playback->second->source, AL_SOURCE_STATE, &state);
                const ALenum error = alGetError();
                if (error != AL_NO_ERROR) {
                    ++playback;
                    continue;
                }

                if (state == AL_STOPPED) {
                    impl->releasePlayback(*playback->second);
                    playback = group->second.erase(playback);
                    continue;
                }
            }
            ++playback;
        }

        if (group->second.empty()) {
            group = impl->groups.erase(group);
        } else {
            ++group;
        }
    }
}

} // namespace knot
