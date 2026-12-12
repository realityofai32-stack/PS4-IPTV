// NG25: V7 reads one stream at a time (a second connection to the provider while a film plays can make the provider
// close the stream: source_sheet.cpp). Background reads of a stream's file made while nothing plays (the subtitle check
// after a film stopped, app/subtitle_check_service.h) register their cancel flag here; Playback sets them all at once,
// on the calling thread, before mpv opens anything.

#ifndef PS4IPTV_NETWORK_NETGUARD_H
#define PS4IPTV_NETWORK_NETGUARD_H

#include <atomic>
#include <memory>

namespace netguard {

    using Flag = std::shared_ptr<std::atomic<bool>>;

    // a stream is about to be opened: every registered flag is set (any thread)
    void streamOpening();

    // how many times streamOpening() ran
    unsigned generation();

    // while it lives, `flag` is set by streamOpening(); set at once when a stream opened since `since`
    class Hold {
    public:
        Hold(Flag flag, unsigned since);
        ~Hold();
        Hold(const Hold &) = delete;
        Hold &operator=(const Hold &) = delete;

    private:
        Flag flag;
    };
}

#endif // PS4IPTV_NETWORK_NETGUARD_H
