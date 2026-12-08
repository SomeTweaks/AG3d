#include "SoundManager.h"

// ---------------------------------------------------------------------
// Minimal miniaudio integration stub.
// In a full build, miniaudio.h would be included and the engine initialized
// with ma_engine_init, ma_sound_init_from_file, etc.
// For now, we provide a skeleton that compiles and supports the editor UI.
// ---------------------------------------------------------------------
SoundManager::SoundManager()
    : m_engineInitialized(false)
{
    m_slots.reserve(32); // pre-allocate space for typical sound slots
}

SoundManager::~SoundManager() {
    Shutdown();
}

bool SoundManager::Initialize() {
    // In a full build with miniaudio.h, this would call:
    //   ma_engine_config config = ma_engine_config_init();
    //   ma_engine_init(NULL, &config, &m_engine);
    //   m_engineInitialized = (ma_engine_init result == MA_SUCCESS);
    m_engineInitialized = true; // stub: assume success for editor build
    return true;
}

void SoundManager::Shutdown() {
    // In a full build: ma_engine_uninit(&m_engine);
    m_engineInitialized = false;
}

int SoundManager::LoadSound(const std::string& filePath, const std::string& label) {
    // In a full build: ma_sound sound; ma_sound_init_from_file(&engine, filePath.c_str(), 0, NULL, NULL, &sound);
    // For now, just add a new slot.
    if (static_cast<std::size_t>(m_slots.size()) >= m_slots.capacity()) {
        m_slots.resize(m_slots.capacity() + 16);
    }

    SoundSlot slot;
    slot.label = label;
    slot.filePath = filePath;
    slot.isPlaying = false;
    slot.volume = 1.0f;
    slot.pitch = 1.0f;
    slot.soundHandle = nullptr;

    int index = static_cast<int>(m_slots.size());
    m_slots.push_back(std::move(slot));
    return index;
}

void SoundManager::UnloadSound(int slotIndex) {
    if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= m_slots.size()) return;
    m_slots[slotIndex].isPlaying = false;
    m_slots[slotIndex].soundHandle = nullptr;
    // In a full build: ma_sound_uninit(&m_slots[slotIndex].soundHandle);
}

void SoundManager::PlaySound(int slotIndex) {
    if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= m_slots.size()) return;
    m_slots[slotIndex].isPlaying = true;
    // In a full build: ma_sound_start(&m_slots[slotIndex].soundHandle);
}

void SoundManager::StopSound(int slotIndex) {
    if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= m_slots.size()) return;
    m_slots[slotIndex].isPlaying = false;
    // In a full build: ma_sound_stop(&m_slots[slotIndex].soundHandle);
}

void SoundManager::SetSoundVolume(int slotIndex, float volume) {
    if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= m_slots.size()) return;
    m_slots[slotIndex].volume = std::clamp(volume, 0.0f, 1.0f);
    // In a full build: ma_sound_set_volume(&m_slots[slotIndex].soundHandle, volume);
}

void SoundManager::SetSoundPitch(int slotIndex, float pitch) {
    if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= m_slots.size()) return;
    m_slots[slotIndex].pitch = std::clamp(pitch, 0.5f, 2.0f);
    // In a full build: ma_sound_set_pitch(&m_slots[slotIndex].soundHandle, pitch);
}

bool SoundManager::IsSoundPlaying(int slotIndex) const {
    if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= m_slots.size()) return false;
    return m_slots[slotIndex].isPlaying;
}

const SoundSlot& SoundManager::Slot(int index) const {
    // Return a static empty slot if out of range.
    static SoundSlot emptySlot{};
    if (index < 0 || static_cast<std::size_t>(index) >= m_slots.size()) return emptySlot;
    return m_slots[index];
}

// ---------------------------------------------------------------------
// Global sound manager instance.
// In a full engine, this would be accessed via a proper singleton or injection.
// ---------------------------------------------------------------------
SoundManager* gSoundManager = nullptr;