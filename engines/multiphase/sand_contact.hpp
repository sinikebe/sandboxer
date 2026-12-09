#pragma once
#include "domain.hpp"

namespace multi {
// Sand that can carry a contact stress through shared faces, within the
// finite depth and lateral reach of the imposed load. Air and water carry
// no granular shear. Coordinates and thin barriers use source pixels.
class SandContact {
    int left, top, width, height;
    std::vector<uint8_t> member;

  public:
    template<class Read>
    SandContact(int x0, int y0, int x1, int y1, int first, int end, int y, Read read)
        : left(x0), top(y0), width(x1-x0), height(y1-y0), member(size_t(width) * height) {
        std::vector<int> queue;
        auto visit = [&](int x, int row) {
            const int i = row * width + x;
            if (member[i] || read(left + x, top + row) != SBX_SABLE) return;
            member[i] = 1;
            queue.push_back(i);
        };
        for (int x = first; x < end; ++x) visit(x-left, y-top);
        for (size_t j = 0; j < queue.size(); ++j) {
            const int x = queue[j] % width, row = queue[j] / width;
            if (x > 0) visit(x-1, row);
            if (x+1 < width) visit(x+1, row);
            if (row > 0) visit(x, row-1);
            if (row+1 < height) visit(x, row+1);
        }
    }

    bool contains(int x, int y) const {
        return x >= left && x < left+width && y >= top && y < top+height &&
               member[(y-top)*width + x-left];
    }
};
} // namespace multi
