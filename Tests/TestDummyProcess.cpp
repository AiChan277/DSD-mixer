#include <chrono>
#include <thread>

int main()
{
    // Helper executable used by M1-09 integration test to verify delayed app-capture rebinding.
    std::this_thread::sleep_for(std::chrono::seconds(15));
    return 0;
}
