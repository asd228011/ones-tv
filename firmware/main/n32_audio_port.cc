#include "n32_audio.h"

extern "C" {
#include "audio.h"
}

namespace radio {

bool N32Audio::Init()
{
    // The UART link, queue and writer task are set up by audio_init() at boot.
    return true;
}

bool N32Audio::Start()
{
    audio_flush();
    return true;
}

void N32Audio::Stop()
{
    audio_flush();
}

void N32Audio::SetVolume(int volume)
{
    if (volume < 0) volume = 0;
    if (volume > 100) volume = 100;
    volume_ = volume;
    audio_set_volume(volume);
}

int N32Audio::Write(const int16_t* samples, int sample_count)
{
    if (samples == nullptr || sample_count <= 0) return 0;

    // 16-bit signed -> 8-bit unsigned, the only format the N32 takes. Volume is
    // applied inside audio_push_pcm, so it must not be applied twice here.
    static uint8_t buf[1024];
    int done = 0;
    while (done < sample_count) {
        int chunk = sample_count - done;
        if (chunk > static_cast<int>(sizeof(buf))) chunk = static_cast<int>(sizeof(buf));
        for (int i = 0; i < chunk; i++) {
            int v = samples[done + i] + 32768;
            buf[i] = static_cast<uint8_t>(v >> 8);
        }
        audio_push_pcm(buf, static_cast<size_t>(chunk));
        done += chunk;
    }
    return sample_count;
}

}  // namespace radio
