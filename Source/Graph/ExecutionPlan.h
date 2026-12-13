#pragma once

#include "Graph/GraphTypes.h"
#include <cstdint>
#include <vector>

namespace dsd
{
    struct PlannedNode
    {
        NodeId id{0};
        NodeType type{NodeType::Channel};
        int entityIndex{-1};
        int numChannels{2};
        int stageIndex{0};
        int topologicalRank{0};
        int pathCumulativeLatencySamples{0};
        int pdcDelaySamples{0};
        std::vector<NodeId> inputNodeIds;
    };

    struct ExecutionStage
    {
        int stageIndex{0};
        std::vector<uint32_t> plannedNodeIndices;
    };

    struct ExecutionPlan
    {
        uint64_t planVersion{0};
        bool pdcEnabled{true};
        bool usesExtendedBuses{false};
        int maxPathLatencySamples{0};

        std::vector<PlannedNode> nodes;
        std::vector<uint32_t> topologicalOrder;
        std::vector<ExecutionStage> stages;

        // Flat wait-free lookup indexed by channel index for audio-thread PDC application.
        std::vector<int> channelPdcDelaySamples;
        std::vector<int> channelIntrinsicLatencySamples;

        int findNodeIndex(NodeId id) const noexcept
        {
            for (size_t i = 0; i < nodes.size(); ++i)
                if (nodes[i].id == id)
                    return static_cast<int>(i);
            return -1;
        }

        const ExecutionStage* getStage(size_t index) const noexcept
        {
            if (index < stages.size())
                return &stages[index];
            return nullptr;
        }
    };
} // namespace dsd
