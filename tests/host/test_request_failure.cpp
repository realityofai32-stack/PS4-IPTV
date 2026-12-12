// When a failed network request becomes the end of playback (src/player/request_failure.h), step by step with the
// statistics as they arrive: every 0.25 s.

#include <functional>

#include "check.h"
#include "../../src/player/request_failure.h"

using namespace requestfailure;

namespace {

    const Failure GONE = {404, "gone", "HTTP error 404"}, REFUSED = {403, "refused", "HTTP error 403"};

    struct Stream {
        Watch watch;
        double now = 0, position = 0, end = 0;
        bool arriving = true, started = true, loaded = true;

        // Plays until `until`: data arrives at `speed` seconds of stream a second while `arriving`. Returns when
        // playback is given up, or -1.
        double play(double until, double speed, const std::function<void(double)> &before = nullptr) {
            while (now < until) {
                now += 0.25;
                if (before) {
                    before(now);
                }
                end += arriving ? speed * 0.25 : 0;
                const bool waiting = started && end - position < 0.1;
                position += started && !waiting ? 0.25 : 0;
                if (loaded) {
                    watch.buffer({end, arriving, waiting}, now);
                }
                if (watch.giveUp(loaded, started, now)) {
                    return now;
                }
            }
            return -1;
        }
    };
}

TEST(request_failure_a_missing_piece_is_not_the_end) {
    // HLS: one piece is missing, the next ones arrive. Also in front of the first picture (it is read ahead).
    for (bool started: {true, false}) {
        Stream s;
        s.started = started;
        CHECK(s.play(5, 2) < 0 && !s.watch.open());
        s.watch.failed(GONE, s.now);
        CHECK(s.watch.open() && s.watch.failure().kind == 404);
        CHECK(s.play(8, 2) < 0);
        CHECK(!s.watch.open() && s.watch.failure().message.empty());   // closed: a later end has nothing to do with it
        CHECK(s.play(120, 1.5) < 0);
    }
}

TEST(request_failure_what_is_buffered_plays_first) {
    // The server is gone in the middle of a film, with 7 seconds in the buffer.
    Stream s;
    s.end = 7;
    CHECK(s.play(5, 1) < 0);
    s.arriving = false;
    s.watch.failed(REFUSED, s.now);
    const double buffered = s.end - s.position;
    const double gaveUp = s.play(60, 0);
    CHECK(buffered > 6);
    CHECK(gaveUp >= 5 + buffered + Watch::EMPTY - 0.5 && gaveUp <= 5 + buffered + Watch::EMPTY + 1.5);
    CHECK(s.watch.open() && s.watch.failure().kind == 403);   // the end can say why (an expired link)
}

TEST(request_failure_data_on_its_way_does_not_count_as_new) {
    // Statistics lag: what arrived before the failure can show up after it. It must stay open, so that the end of the
    // buffered part is explained by it.
    Stream s;
    s.end = 10;
    CHECK(s.play(3, 1) < 0);
    s.watch.failed(GONE, s.now);
    CHECK(s.play(3.5, 8) < 0);    // 4 more seconds of stream that were on their way
    s.arriving = false;
    CHECK(s.play(8, 0) < 0 && s.watch.open());
    // ... but real new data closes it, also much later
    s.arriving = true;
    CHECK(s.play(10, 2) < 0 && !s.watch.open());
}

TEST(request_failure_a_dead_stream_is_given_up_quickly) {
    {
        Stream s;   // loaded, no picture, and nothing arrives
        s.started = s.arriving = false;
        s.watch.failed(GONE, s.now);
        const double at = s.play(60, 0);
        CHECK(at >= Watch::NOTHING_YET && at <= Watch::NOTHING_YET + 0.5);
    }
    {
        Stream s;   // the file does not even open: no statistics at all
        s.started = s.arriving = s.loaded = false;
        s.watch.failed(GONE, s.now);
        const double at = s.play(60, 0);
        CHECK(at >= Watch::OPENING && at <= Watch::OPENING + 0.5);
    }
    {
        Stream s;   // slow, but it comes: never given up here (the opening has its own time limit)
        s.started = false;
        s.watch.failed(GONE, s.now);
        CHECK(s.play(4, 0.01) < 0 && s.watch.open() && s.play(30, 0.01) < 0);
    }
    {
        Stream s;   // without any failure nothing is given up here, whatever the buffer does
        s.arriving = false;
        CHECK(s.play(60, 0) < 0);
    }
}

TEST(request_failure_waiting_alone_is_not_enough) {
    // Playback waits, but data still arrives (a slow connection): the stall rules decide, not this one.
    Stream s;
    CHECK(s.play(2, 1) < 0);
    s.watch.failed(GONE, s.now);
    s.position = s.end;
    CHECK(s.play(2.5, 0.01) < 0);
    CHECK(s.play(20, 0.01) < 0);
    s.arriving = false;
    const double stopped = s.now;
    const double at = s.play(60, 0);
    CHECK(at >= stopped + Watch::EMPTY && at <= stopped + Watch::EMPTY + 1);
}

TEST(request_failure_playing_again_ends_the_waiting) {
    // It waited for a moment and plays from the buffer again: only a new wait counts, from its own start.
    Watch w;
    w.failed(GONE, 0);
    w.buffer({10, false, true}, 1);
    w.buffer({10, false, false}, 1.5);
    CHECK(!w.giveUp(true, true, 10) && !w.giveUp(true, true, 100));
    w.buffer({10, false, true}, 100);
    CHECK(!w.giveUp(true, true, 100 + Watch::EMPTY - 0.1) && w.giveUp(true, true, 100 + Watch::EMPTY));
}

TEST(request_failure_a_series_keeps_its_first_reason) {
    // FFmpeg may ask for the same piece again and again: it must not postpone the end for ever.
    Stream s;
    s.started = s.arriving = false;
    s.watch.failed(REFUSED, s.now);
    const double at = s.play(60, 0, [&s](double now) { s.watch.failed(GONE, now); });
    CHECK(at >= Watch::NOTHING_YET && at <= Watch::NOTHING_YET + 0.5);
    CHECK(s.watch.failure().kind == 403);

    s.watch.reset();   // a new file, or a seek
    CHECK(!s.watch.open() && !s.watch.giveUp(true, false, 1000) && !s.watch.giveUp(false, false, 1000));
    s.watch.failed(GONE, 1000);
    CHECK(s.watch.failure().kind == 404 && !s.watch.giveUp(true, false, 1004) && s.watch.giveUp(true, false, 1005));
}

TEST(request_failure_knows_the_real_end_of_a_film) {
    CHECK(realEnd(7190, 7200) && realEnd(7170, 7200) && !realEnd(7169, 7200) && !realEnd(3600, 7200));
    CHECK(!realEnd(14.1, 29.7) && !realEnd(28, 29.7) && realEnd(28.3, 29.7));   // a short video: its last 5 %
    CHECK(!realEnd(100, 0) && !realEnd(0, 0));                                   // a live channel, or not known
}
