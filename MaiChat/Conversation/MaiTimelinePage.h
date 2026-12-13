#pragma once

#include <cstddef>
#include <optional>
#include <utility>

// A visual page counts a contiguous group once, even when expanded. A missing
// key is a standalone row and ends the current run. Adapters own key semantics
// and durable cursors; the counter never rewrites a message or stores a widget.
template <class Key>
class MaiTimelinePage {
public:
    explicit MaiTimelinePage(std::size_t limit) : limit_(limit) {}

    bool include(std::optional<Key> key) {
        if (!key || key != previous_) {
            if (count_ >= limit_) return false;
            ++count_;
        }
        previous_ = std::move(key);
        return true;
    }

    std::size_t count() const { return count_; }

private:
    std::size_t count_ = 0;
    std::size_t limit_;
    std::optional<Key> previous_;
};
