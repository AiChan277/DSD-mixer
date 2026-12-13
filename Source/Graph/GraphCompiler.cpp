#include "Graph/GraphCompiler.h"
#include "Audio/AudioTypes.h"
#include "DSP/CompensationDelay.h"
#include <algorithm>
#include <queue>
#include <unordered_map>

namespace dsd
{
    namespace
    {
        constexpr NodeId kSourceBaseId  = 1u;
        constexpr NodeId kChannelBaseId = 1001u;
        constexpr NodeId kOutputBaseId  = 2001u;
        constexpr NodeId kGroupBaseId   = 3001u;
        constexpr NodeId kAuxBaseId     = 4001u;
        constexpr NodeId kVcaBaseId     = 5001u;
        constexpr NodeId kMasterBaseId  = 6001u;
        constexpr NodeId kMatrixBaseId   = 7001u;
        constexpr NodeId kMonitorBaseId  = 8001u;
        constexpr NodeId kMixMinusBaseId = 9001u;
    } // namespace

    SignalGraph GraphCompiler::buildV2ConsoleGraph(const V2ConsoleGraphConfig& cfg)
    {
        SignalGraph graph;
        const int chCount  = std::max(0, cfg.numChannels);
        const int grpCount = std::max(0, cfg.numGroups);
        const int auxCount = std::max(0, cfg.numAux);
        const int vcaCount = std::max(0, cfg.numVcas);
        const int mstCount = std::max(0, cfg.numMasters);
        const int mtxCount = std::max(0, cfg.numMatrices);
        const int monCount = std::max(0, cfg.numMonitors);
        const int outCount = std::max(0, cfg.numOutputs);

        for (int v = 0; v < vcaCount; ++v)
            graph.addNode({ kVcaBaseId + static_cast<NodeId>(v), NodeType::VCA, v, 0, 0, "VCA " + std::to_string(v + 1) });

        for (int i = 0; i < chCount; ++i)
        {
            const int lat = (i < static_cast<int>(cfg.channelLatencies.size()))
                                ? std::max(0, cfg.channelLatencies[static_cast<size_t>(i)])
                                : 0;
            graph.addNode({ kSourceBaseId + static_cast<NodeId>(i), NodeType::Source, i, 2, 0, "Source " + std::to_string(i + 1) });
            graph.addNode({ kChannelBaseId + static_cast<NodeId>(i), NodeType::Channel, i, 2, lat, "Channel " + std::to_string(i + 1) });
            graph.addEdge(kSourceBaseId + static_cast<NodeId>(i), kChannelBaseId + static_cast<NodeId>(i), false, i);
        }

        for (int g = 0; g < grpCount; ++g)
        {
            graph.addNode({ kGroupBaseId + static_cast<NodeId>(g), NodeType::Group, g, 2, 0, "Group " + std::to_string(g + 1) });
            for (int c = 0; c < chCount; ++c)
                graph.addEdge(kChannelBaseId + static_cast<NodeId>(c), kGroupBaseId + static_cast<NodeId>(g), false, c);
        }

        for (int a = 0; a < auxCount; ++a)
        {
            graph.addNode({ kAuxBaseId + static_cast<NodeId>(a), NodeType::Aux, a, 2, 0, "Aux " + std::to_string(a + 1) });
            for (int c = 0; c < chCount; ++c)
                graph.addEdge(kChannelBaseId + static_cast<NodeId>(c), kAuxBaseId + static_cast<NodeId>(a), true, c);
            for (int g = 0; g < grpCount; ++g)
                graph.addEdge(kGroupBaseId + static_cast<NodeId>(g), kAuxBaseId + static_cast<NodeId>(a), false, g);
        }

        for (int m = 0; m < mstCount; ++m)
        {
            const NodeId mstId = kMasterBaseId + static_cast<NodeId>(m);
            graph.addNode({ mstId, NodeType::Master, m, 2, 0, "Master " + std::to_string(m + 1) });
            for (int c = 0; c < chCount; ++c)
                graph.addEdge(kChannelBaseId + static_cast<NodeId>(c), mstId, false, c);
            for (int g = 0; g < grpCount; ++g)
                graph.addEdge(kGroupBaseId + static_cast<NodeId>(g), mstId, false, g);
        }

        for (int x = 0; x < mtxCount; ++x)
        {
            const NodeId mtxId = kMatrixBaseId + static_cast<NodeId>(x);
            graph.addNode({ mtxId, NodeType::Matrix, x, 2, 0, "Matrix " + std::to_string(x + 1) });
            for (int m = 0; m < mstCount; ++m)
                graph.addEdge(kMasterBaseId + static_cast<NodeId>(m), mtxId, false, m);
            for (int g = 0; g < grpCount; ++g)
                graph.addEdge(kGroupBaseId + static_cast<NodeId>(g), mtxId, false, g);
            for (int a = 0; a < auxCount; ++a)
                graph.addEdge(kAuxBaseId + static_cast<NodeId>(a), mtxId, false, a);
        }

        for (int n = 0; n < monCount; ++n)
        {
            const NodeId monId = kMonitorBaseId + static_cast<NodeId>(n);
            graph.addNode({ monId, NodeType::Monitor, n, 2, 0, "Monitor " + std::to_string(n + 1) });
            for (int m = 0; m < mstCount; ++m)
                graph.addEdge(kMasterBaseId + static_cast<NodeId>(m), monId, false, m);
            for (int x = 0; x < mtxCount; ++x)
                graph.addEdge(kMatrixBaseId + static_cast<NodeId>(x), monId, false, x);
            for (int a = 0; a < auxCount; ++a)
                graph.addEdge(kAuxBaseId + static_cast<NodeId>(a), monId, false, a);
        }

        for (int o = 0; o < outCount; ++o)
        {
            const NodeId outId = kOutputBaseId + static_cast<NodeId>(o);
            graph.addNode({ outId, NodeType::Output, o, 2, 0, "Output " + std::to_string(o + 1) });
            for (int x = 0; x < mtxCount; ++x)
                graph.addEdge(kMatrixBaseId + static_cast<NodeId>(x), outId, false, x);
            for (int n = 0; n < monCount; ++n)
                graph.addEdge(kMonitorBaseId + static_cast<NodeId>(n), outId, false, n);
        }

        if (cfg.includeMixMinus && outCount > 0)
        {
            for (int c = 0; c < chCount; ++c)
            {
                const NodeId mmId = kMixMinusBaseId + static_cast<NodeId>(c);
                graph.addNode({ mmId, NodeType::MixMinus, c, 2, 0, "MixMinus " + std::to_string(c + 1) });
                if (mstCount > 0)
                    graph.addEdge(kMasterBaseId, mmId, false, c);
                else
                    graph.addEdge(kChannelBaseId + static_cast<NodeId>(c), mmId, false, c);
                graph.addEdge(mmId, kOutputBaseId, false, c);
            }
        }

        return graph;
    }

    SignalGraph GraphCompiler::buildMixerGraph(int numChannels,
                                               int numOutputs,
                                               const std::vector<int>& channelLatencies)
    {
        SignalGraph graph;
        const int chCount  = std::max(0, numChannels);
        const int outCount = std::max(0, numOutputs);

        for (int i = 0; i < chCount; ++i)
        {
            GraphNode src;
            src.id = kSourceBaseId + static_cast<NodeId>(i);
            src.type = NodeType::Source;
            src.entityIndex = i;
            src.numChannels = 2;
            src.name = "Source " + std::to_string(i + 1);
            graph.addNode(std::move(src));

            GraphNode ch;
            ch.id = kChannelBaseId + static_cast<NodeId>(i);
            ch.type = NodeType::Channel;
            ch.entityIndex = i;
            ch.numChannels = 2;
            ch.latencySamples = (i < static_cast<int>(channelLatencies.size()))
                                ? std::max(0, channelLatencies[static_cast<size_t>(i)])
                                : 0;
            ch.name = "Channel " + std::to_string(i + 1);
            graph.addNode(std::move(ch));

            graph.addEdge(kSourceBaseId + static_cast<NodeId>(i),
                          kChannelBaseId + static_cast<NodeId>(i),
                          false,
                          i);
        }

        for (int o = 0; o < outCount; ++o)
        {
            GraphNode out;
            out.id = kOutputBaseId + static_cast<NodeId>(o);
            out.type = NodeType::Output;
            out.entityIndex = o;
            out.numChannels = 2;
            out.name = "Output " + std::to_string(o + 1);
            graph.addNode(std::move(out));

            for (int c = 0; c < chCount; ++c)
            {
                graph.addEdge(kChannelBaseId + static_cast<NodeId>(c),
                              kOutputBaseId + static_cast<NodeId>(o),
                              false,
                              c * outCount + o);
            }
        }

        return graph;
    }

    GraphCompileResult GraphCompiler::compile(const SignalGraph& graph,
                                              bool pdcEnabled,
                                              uint64_t planVersion)
    {
        GraphCompileResult result;
        const size_t n = graph.nodes.size();
        if (n == 0)
        {
            result.errorMessage = "Signal graph contains no nodes";
            return result;
        }

        std::unordered_map<NodeId, size_t> idToIdx;
        idToIdx.reserve(n);

        for (size_t i = 0; i < n; ++i)
        {
            const auto& node = graph.nodes[i];
            if (node.id == 0)
            {
                result.errorMessage = "Node id 0 is reserved";
                return result;
            }
            if (!idToIdx.emplace(node.id, i).second)
            {
                result.errorMessage = "Duplicate node id: " + std::to_string(node.id);
                return result;
            }
            if (node.type != NodeType::VCA && node.numChannels <= 0)
            {
                result.errorMessage = "Audio node has invalid channel count: " + std::to_string(node.id);
                return result;
            }
            if (node.latencySamples < 0)
            {
                result.errorMessage = "Node has negative latency: " + std::to_string(node.id);
                return result;
            }
        }

        std::vector<std::vector<size_t>> adj(n);
        std::vector<std::vector<size_t>> revAdj(n);
        std::vector<int> inDegree(n, 0);

        for (const auto& edge : graph.edges)
        {
            const auto fromIt = idToIdx.find(edge.fromNode);
            const auto toIt = idToIdx.find(edge.toNode);
            if (fromIt == idToIdx.end() || toIt == idToIdx.end())
            {
                result.errorMessage = "Edge references missing node";
                return result;
            }
            const size_t u = fromIt->second;
            const size_t v = toIt->second;
            if (u == v)
            {
                result.errorMessage = "Self-loop edge on node " + std::to_string(edge.fromNode);
                return result;
            }

            const auto& fromNode = graph.nodes[u];
            const auto& toNode = graph.nodes[v];
            if (fromNode.type != NodeType::VCA && toNode.type != NodeType::VCA
                && fromNode.numChannels != toNode.numChannels)
            {
                result.errorMessage = "Channel count mismatch on edge "
                    + std::to_string(fromNode.id) + " (" + std::to_string(fromNode.numChannels) + "ch) -> "
                    + std::to_string(toNode.id) + " (" + std::to_string(toNode.numChannels) + "ch)";
                return result;
            }

            adj[u].push_back(v);
            revAdj[v].push_back(u);
            ++inDegree[v];
        }

        // Topological sort (Kahn's algorithm) + cycle detection + ASAP stage wave calculation
        std::vector<int> remainingIn = inDegree;
        std::queue<size_t> q;
        std::vector<int> stage(n, 0);

        for (size_t i = 0; i < n; ++i)
        {
            if (remainingIn[i] == 0)
                q.push(i);
        }

        std::vector<uint32_t> topoOrder;
        topoOrder.reserve(n);

        while (!q.empty())
        {
            const size_t u = q.front();
            q.pop();
            topoOrder.push_back(static_cast<uint32_t>(u));

            for (size_t v : adj[u])
            {
                stage[v] = std::max(stage[v], stage[u] + 1);
                if (--remainingIn[v] == 0)
                    q.push(v);
            }
        }

        if (topoOrder.size() != n)
        {
            result.errorMessage = "Cycle detected in signal graph";
            return result;
        }

        // Reachability validation (ARCH 5.2):
        // - Every non-root audio node must be reachable forward from a root (Source or VCA).
        // - If Output nodes exist, every node must reach at least one Output sink (no dead islands/orphans).
        std::vector<bool> forwardReach(n, false);
        std::queue<size_t> fwdQ;
        for (size_t i = 0; i < n; ++i)
        {
            if (graph.nodes[i].type == NodeType::Source || graph.nodes[i].type == NodeType::VCA)
            {
                forwardReach[i] = true;
                fwdQ.push(i);
            }
        }
        while (!fwdQ.empty())
        {
            const size_t u = fwdQ.front();
            fwdQ.pop();
            for (size_t v : adj[u])
            {
                if (!forwardReach[v])
                {
                    forwardReach[v] = true;
                    fwdQ.push(v);
                }
            }
        }

        bool hasOutput = false;
        std::vector<bool> backwardReach(n, false);
        std::queue<size_t> bwdQ;
        for (size_t i = 0; i < n; ++i)
        {
            if (graph.nodes[i].type == NodeType::Output)
            {
                hasOutput = true;
                backwardReach[i] = true;
                bwdQ.push(i);
            }
        }
        while (!bwdQ.empty())
        {
            const size_t v = bwdQ.front();
            bwdQ.pop();
            for (size_t u : revAdj[v])
            {
                if (!backwardReach[u])
                {
                    backwardReach[u] = true;
                    bwdQ.push(u);
                }
            }
        }

        if (!hasOutput)
        {
            result.errorMessage = "Signal graph must contain at least one Output node";
            return result;
        }

        for (size_t i = 0; i < n; ++i)
        {
            // Idle VCA control nodes with no current assignments are valid roots.
            if (graph.nodes[i].type == NodeType::VCA && adj[i].empty())
                continue;
            if (!forwardReach[i] || !backwardReach[i])
            {
                result.errorMessage = "Unreachable node in signal graph: "
                    + std::to_string(graph.nodes[i].id)
                    + (graph.nodes[i].name.empty() ? "" : (" (" + graph.nodes[i].name + ")"));
                return result;
            }
        }

        // Compute path cumulative latencies forward and align per-path PDC delays.
        std::vector<int> pathLat(n, 0);
        int maxPathLatency = 0;
        for (uint32_t idx : topoOrder)
        {
            int maxInLat = 0;
            for (size_t pred : revAdj[idx])
                maxInLat = std::max(maxInLat, pathLat[pred]);
            pathLat[idx] = maxInLat + graph.nodes[idx].latencySamples;
            maxPathLatency = std::max(maxPathLatency, pathLat[idx]);
        }

        // Reverse longest remaining downstream path latency so each branch entering a shared
        // summing point (or sink) aligns cleanly with the slowest sibling path reaching that sink.
        std::vector<int> remainingDownstream(n, 0);
        for (auto it = topoOrder.rbegin(); it != topoOrder.rend(); ++it)
        {
            const size_t u = *it;
            int maxChildTotal = 0;
            for (size_t v : adj[u])
                maxChildTotal = std::max(maxChildTotal, graph.nodes[v].latencySamples + remainingDownstream[v]);
            remainingDownstream[u] = maxChildTotal;
        }

        std::vector<int> pdcDelay(n, 0);
        constexpr int kMaxPdcDelay = CompensationDelay::kMaxDelaySamples;
        if (pdcEnabled)
        {
            const int cappedGlobalMax = std::min(maxPathLatency, kMaxPdcDelay);
            for (size_t i = 0; i < n; ++i)
            {
                if (graph.nodes[i].type == NodeType::Channel && !adj[i].empty())
                {
                    // Align path total (arrival + downstream) to the slowest converging path at each sink.
                    int targetTotalAtSink = 0;
                    for (size_t v : adj[i])
                        targetTotalAtSink = std::max(targetTotalAtSink, pathLat[v] + remainingDownstream[v]);

                    const int ownTotal = pathLat[i] + remainingDownstream[i];
                    const int needed = std::max(0, targetTotalAtSink - ownTotal);
                    pdcDelay[i] = std::min(needed, kMaxPdcDelay);
                }
            }
        }

        auto plan = std::make_unique<ExecutionPlan>();
        plan->planVersion = planVersion;
        plan->pdcEnabled = pdcEnabled;
        plan->maxPathLatencySamples = pdcEnabled ? std::min(maxPathLatency, kMaxPdcDelay) : 0;
        plan->topologicalOrder = topoOrder;
        for (const auto& node : graph.nodes)
        {
            if (node.type != NodeType::Source && node.type != NodeType::Channel && node.type != NodeType::Output)
            {
                plan->usesExtendedBuses = true;
                break;
            }
        }

        int maxStage = 0;
        int maxChannelEntity = -1;
        for (size_t i = 0; i < n; ++i)
        {
            maxStage = std::max(maxStage, stage[i]);
            if (graph.nodes[i].type == NodeType::Channel)
                maxChannelEntity = std::max(maxChannelEntity, graph.nodes[i].entityIndex);
        }

        plan->nodes.resize(n);
        for (size_t rank = 0; rank < topoOrder.size(); ++rank)
        {
            const size_t i = topoOrder[rank];
            const auto& src = graph.nodes[i];
            auto& dst = plan->nodes[i];
            dst.id = src.id;
            dst.type = src.type;
            dst.entityIndex = src.entityIndex;
            dst.numChannels = src.numChannels;
            dst.stageIndex = stage[i];
            dst.topologicalRank = static_cast<int>(rank);
            dst.pathCumulativeLatencySamples = pathLat[i];
            dst.pdcDelaySamples = pdcDelay[i];
            for (size_t pred : revAdj[i])
                dst.inputNodeIds.push_back(graph.nodes[pred].id);
        }

        plan->stages.resize(static_cast<size_t>(maxStage + 1));
        for (int s = 0; s <= maxStage; ++s)
            plan->stages[static_cast<size_t>(s)].stageIndex = s;

        for (uint32_t idx : topoOrder)
            plan->stages[static_cast<size_t>(stage[idx])].plannedNodeIndices.push_back(idx);

        if (maxChannelEntity >= 0)
        {
            plan->channelPdcDelaySamples.assign(static_cast<size_t>(maxChannelEntity + 1), 0);
            plan->channelIntrinsicLatencySamples.assign(static_cast<size_t>(maxChannelEntity + 1), 0);
            for (size_t i = 0; i < plan->nodes.size(); ++i)
            {
                const auto& pn = plan->nodes[i];
                if (pn.type == NodeType::Channel && pn.entityIndex >= 0)
                {
                    plan->channelPdcDelaySamples[static_cast<size_t>(pn.entityIndex)] = pn.pdcDelaySamples;
                    plan->channelIntrinsicLatencySamples[static_cast<size_t>(pn.entityIndex)] = graph.nodes[i].latencySamples;
                }
            }
        }

        result.success = true;
        result.plan = std::move(plan);
        return result;
    }
} // namespace dsd
