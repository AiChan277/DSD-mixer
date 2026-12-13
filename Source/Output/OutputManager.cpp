#include "Output/OutputManager.h"

namespace dsd
{
    OutputManager::OutputManager()
    {
        initializeDefaultOutputs(NUM_OUTPUT_BUSES_LEVEL1);
    }

    void OutputManager::initializeDefaultOutputs(int count)
    {
        outputs.clear();
        outputs.reserve(count);

        const struct { const char* name; int chOffset; bool isMon; } defaultOuts[] = {
            { "STUDIO MONITOR",  0, true }, // OUT 01 connects to Primary Master Output DAC Ch 1-2
            { "HEADPHONES",     -1, true },
            { "OBS / STREAM",   -1, false },
            { "RECORDING",      -1, false }
        };

        for (int i = 0; i < count; ++i)
        {
            std::string name = (i < 4) ? defaultOuts[i].name : ("OUT " + std::to_string(i + 1));
            int offset = (i < 4) ? defaultOuts[i].chOffset : -1;
            bool isMon = (i < 4) ? defaultOuts[i].isMon : false;
            auto bus = std::make_unique<OutputBus>(i + 1, name, offset);
            bus->setMonitor(isMon);
            if (offset >= 0)
                bus->setOutputDeviceName("Default Master Out");
            outputs.push_back(std::move(bus));
        }
    }

    void OutputManager::prepare(double sampleRate, int maxBlockSize)
    {
        for (auto& out : outputs)
        {
            if (out != nullptr)
                out->prepare(sampleRate, maxBlockSize);
        }
    }

    void OutputManager::releaseResources()
    {
        for (auto& out : outputs)
        {
            if (out != nullptr)
                out->releaseResources();
        }
    }

    void OutputManager::processOutputs(int numSamples)
    {
        for (auto& out : outputs)
        {
            if (out != nullptr)
                out->processBlock(numSamples);
        }
    }

    void OutputManager::reclaimRetiredSinks()
    {
        for (auto& out : outputs)
        {
            if (out != nullptr)
                out->reclaimRetiredSinks();
        }
    }

    void OutputManager::writeToDeviceOutputs(float* const* outputChannelData,
                                             int numOutputChannels,
                                             int numSamples,
                                             int sampleOffset)
    {
        if (outputChannelData == nullptr || numOutputChannels <= 0 || numSamples <= 0 || sampleOffset < 0)
            return;

        // Clear output hardware buffers first
        for (int ch = 0; ch < numOutputChannels; ++ch)
        {
            if (outputChannelData[ch] != nullptr)
                std::fill_n(outputChannelData[ch] + sampleOffset, numSamples, 0.0f);
        }

        // Sum output buses to physical device channels based on channel offset.
        // OutputBus::processBlock fades mute over 3 ms and zeroes busBuffer once settled,
        // so keeping muted buses in the sum avoids a hard sample-0 cut on primary hardware outs.
        for (const auto& out : outputs)
        {
            if (out == nullptr)
                continue;

            const int offset = out->getDeviceChannelOffset();
            if (offset < 0)  // null/unassigned output
                continue;

            const auto& buf = out->getBuffer();
            const int safeSamples = std::min(numSamples, buf.getNumSamples());
            if (safeSamples <= 0)
                continue;

            // Left
            if (offset < numOutputChannels && outputChannelData[offset] != nullptr)
            {
                const float* srcL = buf.getReadPointer(0);
                float* dstL = outputChannelData[offset] + sampleOffset;
                for (int i = 0; i < safeSamples; ++i)
                    dstL[i] += srcL[i];
            }

            // Right
            if (offset + 1 < numOutputChannels && outputChannelData[offset + 1] != nullptr)
            {
                const float* srcR = buf.getReadPointer(1);
                float* dstR = outputChannelData[offset + 1] + sampleOffset;
                for (int i = 0; i < safeSamples; ++i)
                    dstR[i] += srcR[i];
            }
        }

        // Apply transparent output limiting protection so signals never digital-clip or wrap at DAC
        for (int ch = 0; ch < numOutputChannels; ++ch)
        {
            if (outputChannelData[ch] != nullptr)
            {
                float* p = outputChannelData[ch] + sampleOffset;
                for (int i = 0; i < numSamples; ++i)
                {
                    const float x = p[i];
                    if (x > 0.988f)
                        p[i] = 0.988f + 0.0119f * std::tanh((x - 0.988f) / 0.0119f);
                    else if (x < -0.988f)
                        p[i] = -0.988f + 0.0119f * std::tanh((x + 0.988f) / 0.0119f);
                }
            }
        }
    }

    OutputBus* OutputManager::getOutput(int index) noexcept
    {
        if (index >= 0 && index < static_cast<int>(outputs.size()))
            return outputs[index].get();
        return nullptr;
    }

    const OutputBus* OutputManager::getOutput(int index) const noexcept
    {
        if (index >= 0 && index < static_cast<int>(outputs.size()))
            return outputs[index].get();
        return nullptr;
    }
} // namespace dsd
