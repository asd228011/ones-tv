#pragma once

// Adapter with the same shape as the 4in1 board's N32Audio class, but backed by
// this firmware's audio module (the UART link, queue and writer task are already
// tuned here; the ported player only needs somewhere to push PCM).

#include <cstdint>

namespace radio {

class N32Audio {
public:
    N32Audio() = default;

    bool Init();
    bool Start();
    void Stop();

    void SetVolume(int volume);
    int volume() const { return volume_; }

    // 16-bit signed mono at kOutputSampleRate; converts and queues internally.
    int Write(const int16_t* samples, int sample_count);

    int Level() { return 0; }
    bool ready() const { return true; }

private:
    int volume_ = 80;
};

}  // namespace radio
