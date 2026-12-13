#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace dsd
{
    enum class NodeType
    {
        Source = 0,
        Channel,
        Group,
        VCA,
        Aux,
        MixMinus,
        Master,
        Matrix,
        Monitor,
        Output
    };

    using NodeId = uint32_t;

    struct GraphNode
    {
        NodeId id{0};
        NodeType type{NodeType::Channel};
        int entityIndex{-1};
        int numChannels{2};
        int latencySamples{0};
        std::string name;
    };

    struct GraphEdge
    {
        NodeId fromNode{0};
        NodeId toNode{0};
        bool preFader{false};
        int routeSlot{-1};
    };

    struct SignalGraph
    {
        std::vector<GraphNode> nodes;
        std::vector<GraphEdge> edges;

        void clear() noexcept
        {
            nodes.clear();
            edges.clear();
        }

        void addNode(GraphNode node)
        {
            nodes.push_back(std::move(node));
        }

        void addEdge(NodeId from, NodeId to, bool preFader = false, int routeSlot = -1)
        {
            edges.push_back(GraphEdge{ from, to, preFader, routeSlot });
        }

        const GraphNode* findNode(NodeId id) const noexcept
        {
            for (const auto& n : nodes)
                if (n.id == id)
                    return &n;
            return nullptr;
        }
    };
} // namespace dsd
