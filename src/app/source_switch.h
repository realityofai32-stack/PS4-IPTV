// NG28-FIX1: the Home source selector's model (screens/source_switcher.cpp, the navigation's source chip).
//
// The sources Home can switch to are the saved sources the user opens: Xtream, M3U, Stalker / MAG, media servers and
// THE Stremio source (one per console: the account with all its add-ons). Stremio add-ons used by the others
// (subtitles-only and streams-only helpers) are never listed, and neither is any other single add-on: an add-on is
// part of the Stremio source, not a source of its own. The list keeps the order of Settings > Sources.
//
// Switching reuses the sign-in flow (screens/connect_screen.cpp): the session is reset (late answers of the previous
// source are ignored: Session::serial, CancelTokens), the new source opens from its saved lists where it has them, its
// own favorites, history and progress come with it (LibraryStore, by iptv::libraryIdOf), settings and downloads are
// the console's and stay. When the new source cannot be opened, the connect screen offers to go back to the previous
// one. Pure: host-tested (tests/host/test_ng28fix1.cpp).

#ifndef PS4IPTV_APP_SOURCE_SWITCH_H
#define PS4IPTV_APP_SOURCE_SWITCH_H

#include <string>
#include <vector>

#include "../iptv/models.h"

namespace sourceswitch {

    struct Entry {
        std::string id;
        std::string name;
        iptv::SourceType type = iptv::SourceType::Xtream;
        bool active = false;
        bool stremio = false;      // the Stremio source (account and add-ons)
        bool signedIn = false;     // the Stremio source holds an account's session
    };

    // the sources the selector lists, in the saved order
    std::vector<Entry> entries(const std::vector<iptv::Profile> &profiles, const std::string &activeId);

    // can `p` be chosen in the selector (and so be the active source)?
    bool listed(const iptv::Profile &p);

    // the index of the active source in `list` (0 when none is active)
    int activeIndex(const std::vector<Entry> &list);

    // up to two letters for the source's round mark: "Ev" -> "E", "Açık Filmler" -> "AF", "my-iptv 2" -> "MI";
    // the first letter or digit of the first two words, upper case (i and ı -> I, ş -> Ş); "?" for a name without any
    std::string initials(const std::string &name);

    // the name in the navigation: at most maxChars characters, else cut with "…" (whole UTF-8 characters)
    std::string shortName(const std::string &name, size_t maxChars);

    enum class Action {
        Stay,     // the active source: nothing to do (the selector closes)
        Switch,   // another source: open it
        Gone      // not saved any more (deleted meanwhile): the list is read again
    };

    Action choose(const std::vector<Entry> &list, const std::string &activeId, const std::string &id);
}

#endif // PS4IPTV_APP_SOURCE_SWITCH_H
