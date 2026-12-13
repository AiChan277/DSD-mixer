#pragma once

#include "Graph/ExecutionPlan.h"
#include <memory>
#include <string>
#include <vector>

namespace dsd
{
    struct GraphCompileResult
    {
        bool success{false};
        std::string errorMessage;
        std::unique_ptr<ExecutionPlan> plan;
    };

    struct V2ConsoleGraphConfig
    {
        int numChannels{32};
        int numGroups{4};
        int numAux{8};
        int numVcas{4};
        int numMasters{1};
        int numMatrices{8};
        int numMonitors{1};
        int numOutputs{8};
        bool includeMixMinus{true};
        std::vector<int> channelLatencies;
    };

    class GraphCompiler
    {
    public:
        static GraphCompileResult compile(const SignalGraph& graph,
                                          bool pdcEnabled = true,
                                          uint64_t planVersion = 1);

        static SignalGraph buildMixerGraph(int numChannels,
                                           int numOutputs,
                                           const std::vector<int>& channelLatencies = {});

        static SignalGraph buildV2ConsoleGraph(const V2ConsoleGraphConfig& cfg = {});
    };
} // namespace dsd
