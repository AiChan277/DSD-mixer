#pragma once

/*
 * DSD Mixer Shared-Memory Telemetry Layout (ARCHITECTURE 12.2, SPEC_CONTROL_PROTOCOLS 4.7)
 *
 * Single source of truth shared between:
 *   - C++ Engine writer (`TelemetryShmWriter`)
 *   - Rust UI reader (`ui/dsd-link` via `build.rs` generated bindings)
 *
 * Keep structs pure C-compatible POD with explicit fields and zero implicit padding.
 * Synchronization uses a single-writer / multi-reader seqlock on TelemetryHeader.sequence:
 *   - Even sequence = stable snapshot ready to read
 *   - Odd sequence  = writer update currently in progress
 */

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum
{
    DSD_TELEMETRY_MAGIC            = 0x4D445344u, /* "DSDM" little-endian */
    DSD_TELEMETRY_SHM_VERSION      = 1u,
    DSD_TELEMETRY_PROTOCOL_VERSION = 2u,
    DSD_TELEMETRY_MAX_CHANNELS     = 32u,
    DSD_TELEMETRY_MAX_BUSES        = 22u, /* 4 groups [0..3], 8 aux [4..11], 1 master [12], 8 matrix [13..20], 1 monitor [21] */
    DSD_TELEMETRY_MAX_OUTPUTS      = 8u,
    DSD_TELEMETRY_MAX_LOUDNESS     = 10u  /* outputs [0..7], master [8], reserved [9] */
};

enum
{
    DSD_TELEMETRY_CLIP_POST    = 1u << 0,
    DSD_TELEMETRY_CLIP_PRE     = 1u << 1,
    DSD_TELEMETRY_LIMITER_ACT  = 1u << 2
};

enum
{
    DSD_TELEMETRY_FLAG_AUDIO_ACTIVE  = 1u << 0,
    DSD_TELEMETRY_FLAG_V2_GRAPH      = 1u << 1,
    DSD_TELEMETRY_FLAG_REMOTE_SERVER = 1u << 2
};

typedef struct TelemetryMeterSlot
{
    float peakL;
    float peakR;
    float rmsL;
    float rmsR;
    float peakHoldL;
    float peakHoldR;
    float gainReductionDb;
    uint32_t clipFlags;
} TelemetryMeterSlot;

typedef struct TelemetryLoudnessSlot
{
    float momentaryLufs;
    float shortTermLufs;
    float integratedLufs;
    float truePeakDb;
    float targetLufs;
    uint32_t valid;
} TelemetryLoudnessSlot;

typedef struct TelemetryHeader
{
    uint64_t sequence;
    uint32_t magic;
    uint32_t version;
    uint32_t structSize;
    uint32_t writerPid;
    uint64_t timestampUs;
    uint32_t sampleRate;
    uint32_t blockSize;
    uint32_t activeChannels;
    uint32_t activeBuses;
    uint32_t activeOutputs;
    uint32_t activeWorkers;
    uint32_t xrunCount;
    uint32_t flags;
    float dspLoadPercent;
    float dspPeakLoadPercent;
    float dspProcessingMs;
    float recallP99Ms;
} TelemetryHeader;

typedef struct TelemetryShmBlock
{
    TelemetryHeader header;
    TelemetryMeterSlot channels[32];
    TelemetryMeterSlot channelInputs[32];
    TelemetryMeterSlot buses[22];
    TelemetryMeterSlot outputs[8];
    TelemetryLoudnessSlot loudness[10];
} TelemetryShmBlock;

#ifdef __cplusplus
}

static_assert(sizeof(TelemetryMeterSlot) == 32, "TelemetryMeterSlot size must be 32 bytes");
static_assert(sizeof(TelemetryLoudnessSlot) == 24, "TelemetryLoudnessSlot size must be 24 bytes");
static_assert(sizeof(TelemetryHeader) == 80, "TelemetryHeader size must be 80 bytes");
static_assert(offsetof(TelemetryHeader, sequence) == 0, "TelemetryHeader.sequence offset must be 0");
static_assert(offsetof(TelemetryHeader, timestampUs) == 24, "TelemetryHeader.timestampUs offset must be 24");
static_assert(offsetof(TelemetryShmBlock, channels) == 80, "TelemetryShmBlock.channels offset must be 80");
static_assert(sizeof(TelemetryShmBlock) == 3328, "TelemetryShmBlock size must be 3328 bytes");
#endif
