// The Downloads screen's multi-selection (host-testable). It holds keys, never copies of items, and follows the list:
// refresh() drops what is gone or finished meanwhile, so a batch action only ever sees what can still be acted on.
// (DownloadManager::cancelAll and the others check each item's state again when they run.)

#ifndef PS4IPTV_DOWNLOADS_SELECTION_H
#define PS4IPTV_DOWNLOADS_SELECTION_H

#include <set>
#include <string>
#include <vector>

#include "download_model.h"

namespace dl {

    class Selection {

    public:

        bool active() const { return on; }

        // starts selecting, with `key` already selected ("" = nothing)
        void begin(const std::string &key);

        void end();

        void toggle(const std::string &key);

        // selects everything unfinished in `items`; when all of it is selected already, clears the selection
        void toggleAll(const std::vector<Item> &items);

        bool allSelected(const std::vector<Item> &items) const;

        // the current list: what is gone or completed leaves the selection; nothing left to select ends it
        void refresh(const std::vector<Item> &items);

        bool has(const std::string &key) const { return keys.count(key) > 0; }

        int count() const { return (int) keys.size(); }

        // the selected keys in the list's order
        std::vector<std::string> inOrder(const std::vector<Item> &items) const;

        // what the selection offers
        struct Actions {
            int pausable = 0;    // queued, downloading, waiting
            int resumable = 0;   // paused or failed, without the ones that would start from 0
        };

        Actions actions(const std::vector<Item> &items) const;

    private:

        bool on = false;
        std::set<std::string> keys;
    };
}

#endif // PS4IPTV_DOWNLOADS_SELECTION_H
