#pragma once
#include "catalog.h"

namespace abser {
// Pick just one file at dispatch time. Scrolling can never leave a backlog
// for a previous screen or cancel a transfer already owned by the worker.
class ThumbnailQueue {
  public:
    // File indices are valid until the list is rebuilt. Scrolling only
    // changes priority, so it needn't re-sort every file in a large folder.
    void refresh() {
        pending = true;
        ordered.clear();
        cursor = 0;
    }

    bool settled(int first, int end, int offset, bool moving, uint64_t now) {
        if (moving || first != beginRow || end != endRow || offset != scrollOffset) {
            beginRow = first;
            endRow = end;
            scrollOffset = offset;
            pending = true;
            readyAt = now + 500;
        }
        return pending && now >= readyAt;
    }

    template<class Eligible>
    const FileEntry* next(const std::vector<FileEntry>& files, const std::vector<size_t>& rows,
                          Eligible eligible, bool video = false) {
        auto candidate = [video](const FileEntry& f) {
            return !f.directory && (f.availability == Availability::OnlineOnly ||
                                    (video && f.availability == Availability::Synced));
        };
        // Always reconsider the current viewport before continuing in the
        // background. Never retain a list of transfers for an old viewport.
        const FileEntry* best = nullptr;
        for (int i = beginRow; i < endRow; ++i) {
            const auto& file = files[rows[i]];
            if (candidate(file) && (!best || file.sizeBytes < best->sizeBytes) && eligible(file))
                best = &file;
        }
        if (best) return best;
        if (video) {
            // rows contains just the filtered list and expanded sections.
            if (ordered.empty()) {
                for (auto index : rows)
                    if (candidate(files[index])) ordered.push_back(index);
                std::stable_sort(ordered.begin(), ordered.end(), [&](size_t a, size_t b) {
                    return files[a].sizeBytes < files[b].sizeBytes;
                });
            }
            while (cursor < ordered.size()) {
                const auto& file = files[ordered[cursor++]];
                if (candidate(file) && eligible(file)) return &file;
            }
        }
        pending = false;
        return nullptr;
    }

  private:
    std::vector<size_t> ordered;
    size_t cursor = 0;
    int beginRow = -1, endRow = -1, scrollOffset = 0;
    uint64_t readyAt = 0;
    bool pending = false;
};
} // namespace abser
