#pragma once
#include "catalog.h"
#include <algorithm>
#include <vector>

namespace abser {
// Files can be resorted freely. The section IDs never depend on file order,
// and the visible list visits only open branches of the current folder.
struct FolderSections {
    struct Section {
        size_t parent = 0;
        int depth = 0;
        bool expanded = false, loading = false, loaded = false;
        int first = -1, end = -1;
        std::vector<size_t> children;
        std::wstring error;
    };
    std::vector<Section> nodes{1};
    std::vector<int> positions;
    void attach(FileEntry& file, size_t parent) {
        file.parent = parent;
        if (file.directory) {
            file.section = nodes.size();
            Section node;
            node.parent = parent;
            node.depth = nodes[parent].depth + 1;
            nodes.push_back(std::move(node));
        }
    }
    void index(const std::vector<FileEntry>& files) {
        for (auto& n : nodes)
            n.children.clear();
        for (size_t i = 0; i < files.size(); ++i)
            nodes[files[i].parent].children.push_back(i);
    }
    template <class Match>
    void flatten(const std::vector<FileEntry>& files, std::vector<size_t>& visible, Match match) {
        visible.clear();
        positions.assign(files.size(), -1);
        // Use a stack for deep trees. After filtering, a matching descendant
        // also keeps its parent headings visible for context.
        struct Cursor {
            size_t section, child;
        };
        std::vector<Cursor> stack{{0, 0}};
        while (!stack.empty()) {
            auto& cur = stack.back();
            auto& node = nodes[cur.section];
            if (cur.child == node.children.size()) {
                node.end = int(visible.size());
                if (cur.section && node.end == node.first + 1 && !match(files[visible.back()])) {
                    positions[visible.back()] = -1;
                    visible.pop_back();
                }
                stack.pop_back();
                continue;
            }
            size_t index = node.children[cur.child++];
            auto& file = files[index];
            if (!file.directory && !match(file))
                continue;
            positions[index] = int(visible.size());
            visible.push_back(index);
            if (file.directory) {
                auto& group = nodes[file.section];
                group.first = positions[index];
                stack.push_back({file.section, group.expanded ? 0 : group.children.size()});
            }
        }
    }
    struct Pin {
        int row, top, height, offset;
    };
    // A heading stays at its slot until its own section's bottom pushes it
    // upward. Nesting consumes another slot only while there is room.
    template <class At, class Top>
    std::vector<Pin> pins(const std::vector<FileEntry>& files, const std::vector<size_t>& visible, int heading,
                          int viewport, At at, Top top) const {
        std::vector<Pin> out;
        if (nodes.size() == 1 || visible.empty() || heading <= 0)
            return out;
        size_t previous = 0;
        for (int slot = 0; slot + heading <= viewport / 2; slot += heading) {
            int row = at(slot);
            if (row < 0 || row >= int(visible.size()))
                break;
            auto& file = files[visible[row]];
            size_t section = file.directory ? file.section : file.parent;
            while (section && nodes[section].parent != previous)
                section = nodes[section].parent;
            if (!section)
                break;
            const auto& node = nodes[section];
            if (!node.expanded || node.end <= node.first + 1 || top(node.first) > slot)
                break;
            int shown = std::clamp(top(node.end) - slot, 0, heading);
            if (!shown)
                break;
            out.push_back({node.first, slot, shown, shown - heading});
            if (shown < heading)
                break;
            previous = section;
        }
        return out;
    }
};
} // namespace abser
