#pragma once

#include "../../Core/Math/AGMath.h"

#include <string>
#include <vector>
#include <map>
#include <variant>

// ---------------------------------------------------------------------
// miniaudio forward declarations / includes.
// miniaudio.h is a single-header library (miniaudio.h) that provides:
//   - ma_engine_init / ma_engine_uninit for device management.
//   - ma_sound_init_from_file / ma_sound_play / ma_sound_is_playing for playback.
//   - ma_resource_manager for loading .wav/.mp3/.ogg.
//
// We include miniaudio.h here as a dependency. In a full integration, miniaudio.h
// would be placed in src/Audio/ThirdParty/ or fetched via CMake.
//
// For now, we provide a minimal wrapper that the rest of the engine can depend on.
// ---------------------------------------------------------------------
// Minimal miniaudio types (subset needed for our use case).
// In a full build, these would come from the actual miniaudio.h header.
//
#ifdef MINAUDIO_H_DEFINED
    // If the full miniaudio.h is already included, these are no-ops.
    struct ma_engine { };
    struct ma_sound { };
    struct ma_result { enum { MA_SUCCESS = 0, MA_ERROR = 1 } ; };
#else
    // Minimal stand-in types so the wrapper compiles without the full header.
    // The real miniaudio.h will provide much richer types.
    struct ma_engine {
        void* pContext;
        void* pDevice;
    };
    struct ma_sound {
        bool isPlaying;
        float durationInSeconds;
    };
    struct ma_result {
        enum { MA_SUCCESS = 0, MA_ERROR = 1 };
    };
#endif

// Result type from audio operations.
using AudioResult = int;

// Helper to check audio result success.
inline bool AudioSUCCEEDED(AudioResult result) { return result == 0; }

// ---------------------------------------------------------------------
// SoundSlot — represents a single sound slot in the editor browser.
// ---------------------------------------------------------------------
struct SoundSlot {
    std::string label;        // e.g. "Footstep", "Scream", "Engine"
    std::string filePath;     // Path to .wav/.mp3/.ogg file
    bool isPlaying;           // Current playback state
    float volume;             // 0.0 .. 1.0
    float pitch;              // 0.5 .. 2.0
    // Internal miniaudio sound object (opaque; managed by SoundManager).
    // In a full build with miniaudio.h, this would be ma_sound.
    void* soundHandle;        // placeholder
};

// ---------------------------------------------------------------------
// SoundManager — wraps miniaudio for playback, loading, and acoustic raycasting.
// ---------------------------------------------------------------------
class SoundManager final {
public:
    SoundManager();
    ~SoundManager();

    // Initialize the audio engine (device setup).
    // Returns true on success.
    bool Initialize();

    // Shut down the audio engine.
    void Shutdown();

    // Load a sound from file. The slot label is used for editor UI binding.
    // Returns the slot index, or -1 on failure.
    int LoadSound(const std::string& filePath, const std::string& label);

    // Unload a sound by slot index.
    void UnloadSound(int slotIndex);

    // Play a sound by slot index.
    void PlaySound(int slotIndex);

    // Stop a sound by slot index.
    void StopSound(int slotIndex);

    // Set volume for a sound slot (0.0 .. 1.0).
    void SetSoundVolume(int slotIndex, float volume);

    // Set pitch for a sound slot (0.5 .. 2.0).
    void SetSoundPitch(int slotIndex, float pitch);

    // Query if a sound is currently playing.
    bool IsSoundPlaying(int slotIndex) const;

    // Get the slot by index.
    [[nodiscard]] const SoundSlot& Slot(int index) const;

    // Get all slots.
    [[nodiscard]] const std::vector<SoundSlot>& Slots() const { return m_slots; }

    // -----------------------------------------------------------------
    // 8-Direction Acoustic Raycast.
    // Computes how the sound should be modified based on the surrounding
    // geometry (open beach vs. narrow alley). This is a simplified acoustic
    // simulation that adjusts reverb_echo parameters.
    // -----------------------------------------------------------------
    // direction: unit vector indicating where the sound is coming from/going to.
    // position: world position of the sound source.
    // Returns a struct with reverb parameters that the gameplay code can use
    // to adjust effects (e.g., send to a reverb plugin).
    // -----------------------------------------------------------------
    struct AcousticResult {
        float reverbAmount;   // 0.0 = dry, 1.0 = wet (hall reverb)
        float echoDelay;      // in milliseconds
        float echoGain;       // 0.0 .. 1.0
    };

    AcousticResult ComputeAcousticRaycast(const Vector3& position, const Vector3& direction) const;

private:
    std::vector<SoundSlot> m_slots;
    // Engine state (in a full build, ma_engine).
    // For now, a minimal stub.
    bool m_engineInitialized;
};

// ---------------------------------------------------------------------
// External accessor: the global sound manager instance.
// In a full engine, this would be a singleton or injected dependency.
// ---------------------------------------------------------------------
extern SoundManager* gSoundManager;