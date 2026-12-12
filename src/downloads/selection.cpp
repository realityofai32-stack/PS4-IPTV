#include "selection.h"

namespace dl {

    void Selection::begin(const std::string &key) {
        on = true;
        keys.clear();
        if (!key.empty()) {
            keys.insert(key);
        }
    }

    void Selection::end() {
        on = false;
        keys.clear();
    }

    void Selection::toggle(const std::string &key) {
        if (!on || key.empty()) {
            return;
        }
        if (!keys.insert(key).second) {
            keys.erase(key);
        }
    }

    bool Selection::allSelected(const std::vector<Item> &items) const {
        bool any = false;
        for (const auto &it: items) {
            if (it.state != State::Completed) {
                any = true;
                if (!has(it.key)) {
                    return false;
                }
            }
        }
        return any;
    }

    void Selection::toggleAll(const std::vector<Item> &items) {
        if (!on) {
            return;
        }
        const bool clear = allSelected(items);
        keys.clear();
        for (const auto &it: items) {
            if (!clear && it.state != State::Completed) {
                keys.insert(it.key);
            }
        }
    }

    void Selection::refresh(const std::vector<Item> &items) {
        if (!on) {
            return;
        }
        std::set<std::string> kept;
        bool any = false;
        for (const auto &it: items) {
            if (it.state != State::Completed) {
                any = true;
                if (has(it.key)) {
                    kept.insert(it.key);
                }
            }
        }
        keys = kept;
        if (!any) {
            end();
        }
    }

    std::vector<std::string> Selection::inOrder(const std::vector<Item> &items) const {
        std::vector<std::string> out;
        for (const auto &it: items) {
            if (has(it.key)) {
                out.push_back(it.key);
            }
        }
        return out;
    }

    Selection::Actions Selection::actions(const std::vector<Item> &items) const {
        Actions a;
        for (const auto &it: items) {
            if (!has(it.key)) {
                continue;
            }
            if (it.state == State::Queued || it.state == State::Downloading || it.state == State::WaitingForNetwork) {
                a.pausable++;
            } else if ((it.state == State::Paused || it.state == State::Failed) && it.problem != Problem::RestartNeeded) {
                a.resumable++;
            }
        }
        return a;
    }
}
