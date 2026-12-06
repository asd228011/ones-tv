#pragma once

// Constants the ported radio player needs. The original lived in the 4in1
// board's radio_config.h, which also carried pin maps and UI settings; only the
// playback numbers are relevant here, and they match that board exactly.

#include <cstddef>
#include <cstdint>

enum class PlayerState {
    kIdle,
    kConnecting,
    kBuffering,
    kPaused,
    kPlaying,
    kReconnecting,
    kError,
};

struct Station {
    const char* name;
    const char* url;
};

// The device output is 24 kHz 8-bit mono; the player produces 16-bit PCM at the
// same rate and the adapter converts.
constexpr uint32_t kOutputSampleRate = 24000;

constexpr size_t kCompressedBufferBytes = 64 * 1024;                 // MP3 bytes, PSRAM
constexpr size_t kPcmBufferBytes = kOutputSampleRate * sizeof(int16_t) * 3;  // ~3 s
constexpr size_t kInitialPrebufferBytes = kPcmBufferBytes / 2;       // ~1.5 s
constexpr size_t kRebufferBytes = kOutputSampleRate * sizeof(int16_t) / 2;
constexpr size_t kPlaybackChunkSamples = 480;                        // 20 ms
constexpr size_t kKeyPollSlackBytes = kPcmBufferBytes / 2;

constexpr int kVolumeMin = 0;
constexpr int kVolumeMax = 100;
constexpr int kDefaultVolume = 80;

// The station list is supplied at runtime by radio_cpp.cpp.
inline const Station* kDefaultStations = nullptr;
inline constexpr int kDefaultStationCount = 0;
