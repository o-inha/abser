#pragma once
#include "catalog.h"

namespace abser {
// Pick just one file at dispatch time. Scrolling can never leave a backlog
// for a previous screen or cancel a transfer already owned by the worker.
class ThumbnailQueue {
  public:
    void refresh() { pending = true; }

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
    const FileEntry* next(const std::vector<FileEntry>& files, const std::vector<size_t>& rows, Eligible eligible) {
        const FileEntry* best = nullptr;
        for (int i = beginRow; i < endRow; ++i) {
            const auto& file = files[rows[i]];
            if (!file.directory && file.availability == Availability::OnlineOnly &&
                (!best || file.sizeBytes < best->sizeBytes) && eligible(file))
                best = &file;
        }
        pending = best != nullptr;
        return best;
    }

  private:
    int beginRow = -1, endRow = -1, scrollOffset = 0;
    uint64_t readyAt = 0;
    bool pending = false;
};
} // namespace abser
