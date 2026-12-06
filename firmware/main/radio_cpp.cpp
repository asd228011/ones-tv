// Bridges the ported C++ radio player to the C side of this firmware.

#include <cstring>

#include "n32_audio.h"
#include "radio_player.h"

namespace {

struct Entry {
    const char* name;
    const char* url;      // nullptr for a server-side (television) entry
    const char* channel;  // server channel id for server-side entries
};

// Local stations first, in the order the UI lists them; the television audio
// entries at the end are played by the network server instead.
const Entry kEntries[] = {
    {"中国之声", "http://lhttp.qtfm.cn/live/15318317/64k.mp3", nullptr},
    {"山西综合广播", "http://lhttp.qtfm.cn/live/20491/64k.mp3", nullptr},
    {"山西经济广播", "http://lhttp.qtfm.cn/live/20501/64k.mp3", nullptr},
    {"山西文艺广播", "http://lhttp.qtfm.cn/live/20485/64k.mp3", nullptr},
    {"山西交通广播", "http://lhttp.qtfm.cn/live/20007/64k.mp3", nullptr},
    {"山西音乐广播", "http://lhttp.qtfm.cn/live/4932/64k.mp3", nullptr},
    {"山西健康之声", "http://lhttp.qtfm.cn/live/20470/64k.mp3", nullptr},
    {"山西农村广播", "http://lhttp.qtfm.cn/live/1186/64k.mp3", nullptr},
    {"山西故事广播", "http://lhttp.qtfm.cn/live/5022511/64k.mp3", nullptr},
    {"太原新闻广播", "http://lhttp.qtfm.cn/live/20006/64k.mp3", nullptr},
    {"太原交通广播", "http://lhttp.qtfm.cn/live/4900/64k.mp3", nullptr},
    {"太原经济广播", "http://lhttp.qtfm.cn/live/4018/64k.mp3", nullptr},
    {"太原音乐广播", "http://lhttp.qtfm.cn/live/1185/64k.mp3", nullptr},
    {"太原老年之声", "http://lhttp.qtfm.cn/live/20211701/64k.mp3", nullptr},
    {"北京文艺广播", "http://lhttp.qtfm.cn/live/333/64k.mp3", nullptr},
    {"合肥文艺广播", "http://lhttp-hw.qtfm.cn/live/1975/64k.mp3", nullptr},
    {"CCTV1伴音", nullptr, "r_tv1"},
    {"新闻频道伴音", nullptr, "r_tv13"},
};
constexpr int kEntryCount = static_cast<int>(sizeof(kEntries) / sizeof(kEntries[0]));

radio::N32Audio g_audio;
radio::RadioPlayer g_player;
Station g_stations[kEntryCount];
int g_local_count = 0;
bool g_ready = false;

void ensure_ready()
{
    if (g_ready) return;

    for (int i = 0; i < kEntryCount; i++) {
        if (kEntries[i].url != nullptr) {
            g_stations[g_local_count].name = kEntries[i].name;
            g_stations[g_local_count].url = kEntries[i].url;
            g_local_count++;
        }
    }

    g_player.AttachAudio(&g_audio);
    g_player.SetStationList(g_stations, g_local_count);
    g_player.SetVolume(kDefaultVolume);
    g_player.Start();
    g_ready = true;
}

}  // namespace

extern "C" {

int rp_count(void)
{
    return kEntryCount;
}

const char* rp_name(int index)
{
    if (index < 0 || index >= kEntryCount) return "";
    return kEntries[index].name;
}

const char* rp_channel(int index)
{
    if (index < 0 || index >= kEntryCount) return "";
    return kEntries[index].channel != nullptr ? kEntries[index].channel : "";
}

void rp_play(int index)
{
    ensure_ready();
    if (index < 0 || index >= g_local_count) return;
    g_player.SelectStation(index);
    g_player.Play();
}

void rp_stop(void)
{
    ensure_ready();
    g_player.Pause();
}

int rp_playing(void)
{
    if (!g_ready) return 0;
    return g_player.paused() ? 0 : 1;
}

int rp_current(void)
{
    if (!g_ready) return -1;
    return g_player.station_index();
}

const char* rp_status_text(void)
{
    if (!g_ready) return "IDLE";
    return g_player.status_text();
}

size_t rp_pcm_available(void)
{
    if (!g_ready) return 0;
    return g_player.pcm_available();
}

}  // extern "C"
