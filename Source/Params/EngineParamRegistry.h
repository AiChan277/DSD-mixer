#pragma once

#include "Control/DSDCPTypes.h"
#include "Params/ParamStore.h"
#include <optional>
#include <string>

namespace dsd
{
    class AudioEngine;

    void registerEngineParameters(ParamStore& store, AudioEngine& engine);
    void syncParamStoreFromEngine(ParamStore& store, const AudioEngine& engine);
    juce::var serializeDuckingStatusVar(const AudioEngine& engine);

    std::optional<std::string> paramIdForV1Command(dsd::control::CommandMethod method,
                                                   int channelIdx0,
                                                   int outputIdx0);
} // namespace dsd
