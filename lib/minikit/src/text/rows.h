// How many screen rows every line of a text takes.  Finding a line by row and
// the row of a line is fast for a million lines, and so are insertions.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace mk {

class RowIndex {
public:
    // `rows(i)` gives the count for the i-th new line; every line has at least
    // one row.  Counts are estimates until set() makes them exact.
    template <class F>
    void assign(int lines, F&& rows)
    {
        blocks_.clear();
        lines_ = 0;
        total_ = 0;
        insert(0, lines, rows);
    }
    template <class F>
    void insert(int line, int count, F&& rows)
    {
        if (count <= 0) return;
        size_t b = 0, i = 0;
        if (blocks_.empty()) blocks_.emplace_back();
        find(line, &b, &i);
        std::vector<uint32_t> tail(blocks_[b].rows.begin() + static_cast<long>(i), blocks_[b].rows.end());
        blocks_[b].rows.resize(i);
        std::vector<Block> fresh;
        Block* block = &blocks_[b];
        // Blocks may grow to twice the size before they are split, so that
        // repeated insertions at one place do not leave tiny blocks.
        size_t full = i + tail.size() + static_cast<size_t>(count) <= 2 * kBlock ? 2 * kBlock : kBlock;
        auto push = [&](uint32_t value) {
            if (block->rows.size() >= full) {
                fresh.emplace_back();
                block = &fresh.back();
                block->rows.reserve(kBlock);
            }
            block->rows.push_back(value);
        };
        for (int k = 0; k < count; k++) push(static_cast<uint32_t>(std::max(1, rows(k))));
        for (uint32_t v : tail) push(v);
        blocks_[b].count();
        for (Block& f : fresh) f.count();
        blocks_.insert(blocks_.begin() + static_cast<long>(b) + 1, std::make_move_iterator(fresh.begin()),
                       std::make_move_iterator(fresh.end()));
        lines_ += count;
        recount();
    }
    void erase(int line, int count)
    {
        size_t b = 0, i = 0;
        find(line, &b, &i);
        while (count > 0 && b < blocks_.size()) {
            auto& rows = blocks_[b].rows;
            size_t n = std::min(rows.size() - i, static_cast<size_t>(count));
            rows.erase(rows.begin() + static_cast<long>(i), rows.begin() + static_cast<long>(i + n));
            blocks_[b].count();
            lines_ -= static_cast<int>(n);
            count -= static_cast<int>(n);
            i = 0;
            b++;
        }
        blocks_.erase(std::remove_if(blocks_.begin(), blocks_.end(), [](const Block& x) { return x.rows.empty(); }),
                      blocks_.end());
        recount();
    }
    // Returns the change of the total.
    int set(int line, int rows, bool exact)
    {
        size_t b = 0, i = 0;
        if (line < 0 || line >= lines_) return 0;
        find(line, &b, &i);
        uint32_t& v = blocks_[b].rows[i];
        int change = rows - static_cast<int>(v & ~kExact);
        v = static_cast<uint32_t>(rows) | (exact ? kExact : 0);
        blocks_[b].sum += change;
        total_ += change;
        return change;
    }
    int rows(int line) const { return static_cast<int>(entry(line) & ~kExact); }
    bool exact(int line) const { return entry(line) & kExact; }
    int lines() const { return lines_; }
    int64_t total() const { return total_; }
    int64_t before(int line) const                  // rows above the line
    {
        size_t b = 0, i = 0;
        if (line >= lines_) return total_;
        find(line, &b, &i);
        int64_t sum = 0;
        for (size_t k = 0; k < b; k++) sum += blocks_[k].sum;
        for (size_t k = 0; k < i; k++) sum += blocks_[b].rows[k] & ~kExact;
        return sum;
    }
    int lineAt(int64_t row) const                   // clamped
    {
        int line = 0;
        for (const Block& b : blocks_) {
            if (row >= b.sum) {
                row -= b.sum;
                line += static_cast<int>(b.rows.size());
                continue;
            }
            for (uint32_t v : b.rows) {
                if (row < static_cast<int64_t>(v & ~kExact)) return line;
                row -= v & ~kExact;
                line++;
            }
        }
        return std::max(0, lines_ - 1);
    }

private:
    static constexpr size_t kBlock = 1024;
    static constexpr uint32_t kExact = 0x80000000u;
    struct Block {
        int64_t sum = 0;
        std::vector<uint32_t> rows;
        void count()
        {
            sum = 0;
            for (uint32_t v : rows) sum += v & ~kExact;
        }
    };
    // Block and index of a line; the end of the last block for lines().
    void find(int line, size_t* block, size_t* index) const
    {
        size_t n = static_cast<size_t>(std::max(line, 0)), b = 0;
        while (b + 1 < blocks_.size() && n >= blocks_[b].rows.size()) n -= blocks_[b++].rows.size();
        *block = b;
        *index = blocks_.empty() ? 0 : std::min(n, blocks_[b].rows.size());
    }
    uint32_t entry(int line) const
    {
        size_t b = 0, i = 0;
        if (line < 0 || line >= lines_) return 1;
        find(line, &b, &i);
        return blocks_[b].rows[i];
    }
    void recount()
    {
        total_ = 0;
        for (const Block& b : blocks_) total_ += b.sum;
    }
    std::vector<Block> blocks_;
    int lines_ = 0;
    int64_t total_ = 0;
};

}  // namespace mk
