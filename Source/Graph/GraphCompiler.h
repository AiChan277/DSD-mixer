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

    class GraphCompiler
    {
    public:
        static GraphCompileResult compile(const SignalGraph& graph,
                                          bool pdcEnabled = true,
                                          uint64_t planVersion = 1);

        static SignalGraph buildMixerGraph(int numChannels,
                                           int numOutputs,
                                           const std::vector<int>& channelLatencies = {});
    };
} // namespace dsd
