#include "Control/StateObserver.h"
#include "Audio/AudioEngine.h"
#include <chrono>

namespace dsd::control
{
    StateObserver::StateObserver(AudioEngine& engine, int timerHz)
        : engine_(engine), timerHz_(std::max(1, timerHz))
    {
        lastSnapshot_ = captureSnapshot(engine_);
    }

    StateObserver::~StateObserver()
    {
        stop();
    }

    void StateObserver::start()
    {
        std::lock_guard<std::mutex> lock(threadMutex_);
        if (running_)
            return;

        if (observerThread_.joinable())
            observerThread_.join();

        running_ = true;
        immediatePollRequested_ = false;
        observerThread_ = std::thread([this] { runLoop(); });
    }

    void StateObserver::stop()
    {
        {
            std::lock_guard<std::mutex> lock(threadMutex_);
            running_ = false;
            wakeCv_.notify_all();
        }

        if (observerThread_.joinable() && observerThread_.get_id() != std::this_thread::get_id())
            observerThread_.join();
    }

    void StateObserver::notifyPollNow()
    {
        std::lock_guard<std::mutex> lock(threadMutex_);
        if (running_)
        {
            immediatePollRequested_ = true;
            wakeCv_.notify_one();
        }
    }

    void StateObserver::setTimerHz(int hz)
    {
        timerHz_.store(std::max(1, hz), std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(threadMutex_);
        if (running_)
            wakeCv_.notify_one();
    }

    void StateObserver::addListener(Listener* l)
    {
        std::lock_guard<std::recursive_mutex> lock(listenersMutex_);
        if (l != nullptr && std::find(listeners_.begin(), listeners_.end(), l) == listeners_.end())
            listeners_.push_back(l);
    }

    void StateObserver::removeListener(Listener* l)
    {
        std::lock_guard<std::recursive_mutex> lock(listenersMutex_);
        listeners_.erase(std::remove(listeners_.begin(), listeners_.end(), l), listeners_.end());
    }

    std::vector<juce::String> StateObserver::pollState()
    {
        auto current = captureSnapshot(engine_);
        std::vector<juce::String> events;

        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            events = diffSnapshots(lastSnapshot_, current);
            if (!events.empty())
                lastSnapshot_ = std::move(current);
        }

        if (!events.empty())
        {
            std::lock_guard<std::recursive_mutex> lock(listenersMutex_);
            for (auto* l : listeners_)
            {
                if (l != nullptr)
                    l->onStateEvents(events);
            }
        }

        return events;
    }

    juce::String StateObserver::pollMeters()
    {
        auto metersJson = makeMetersEventJson(engine_);
        std::lock_guard<std::recursive_mutex> lock(listenersMutex_);
        for (auto* l : listeners_)
        {
            if (l != nullptr)
                l->onMeterEvent(metersJson);
        }
        return metersJson;
    }

    juce::String StateObserver::getFullSyncJson() const
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return makeSyncJson(lastSnapshot_);
    }

    juce::var StateObserver::getFullSyncVar() const
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return makeSyncVar(lastSnapshot_);
    }

    MixerStateSnapshot StateObserver::getLastSnapshot() const
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return lastSnapshot_;
    }

    void StateObserver::runLoop()
    {
        for (;;)
        {
            pollState();

            if (meteringEnabled_.load(std::memory_order_relaxed))
            {
                const auto now = juce::Time::getMillisecondCounter();
                const auto intervalMs = static_cast<juce::uint32>(
                    std::max(DSDCP_METER_MIN_INTERVAL_MS, meterIntervalMs_.load(std::memory_order_relaxed)));

                bool due = false;
                {
                    std::lock_guard<std::mutex> lock(stateMutex_);
                    if (now - lastMeterTimeMs_ >= intervalMs)
                    {
                        lastMeterTimeMs_ = now;
                        due = true;
                    }
                }
                if (due)
                    pollMeters();
            }

            std::unique_lock<std::mutex> lock(threadMutex_);
            if (!running_)
                break;

            const int hz = std::max(1, timerHz_.load(std::memory_order_relaxed));
            const auto period = std::chrono::milliseconds(std::max(1, 1000 / hz));
            wakeCv_.wait_for(lock, period, [this]()
            {
                return !running_ || immediatePollRequested_;
            });
            immediatePollRequested_ = false;
            if (!running_)
                break;
        }
    }

} // namespace dsd::control
