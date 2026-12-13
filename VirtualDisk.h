
#ifndef VIRTUAL_DISK_H
#define VIRTUAL_DISK_H

#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

class VirtualDisk {
public:
    explicit VirtualDisk(const std::string& path = "disk.dat");
    ~VirtualDisk();

    VirtualDisk(const VirtualDisk&) = delete;
    VirtualDisk& operator=(const VirtualDisk&) = delete;

    bool create(uint32_t numBlocks, uint32_t blockSize);
    bool open();
    bool openOrCreate(uint32_t numBlocks, uint32_t blockSize);
    void close();
    bool isOpen() const { return isOpen_; }

    int allocateBlock();
    std::vector<int> allocateBlocks(int count);
    bool freeBlock(int blockId);
    int freeBlocks(const std::vector<int>& blockIds);
    bool isFree(int blockId) const;

    bool readBlock(int blockId, std::vector<char>& out);
    bool writeBlock(int blockId, const char* data, size_t length);

    uint32_t totalBlocks() const { return numBlocks_; }
    uint32_t blockSize() const { return blockSize_; }
    uint32_t freeBlocks() const { return freeCount_; }
    uint32_t usedBlocks() const { return numBlocks_ - freeCount_; }
    uint64_t totalBytes() const { return static_cast<uint64_t>(numBlocks_) * blockSize_; }
    double usagePercent() const;
    uint32_t largestFreeRun() const;
    const std::vector<uint8_t>& bitmap() const { return bitmap_; }
    std::string bitmapString() const;
    std::string toJSON() const;
    bool exportJSON(const std::string& jsonPath) const;
    void printStatus() const;

    const std::string& lastError() const { return lastError_; }
    const std::string& path() const { return path_; }

private:
    bool validId(int blockId) const;
    bool persistBit(int blockId);
    std::streamoff dataOffset(int blockId) const;

    std::string path_;
    std::fstream file_;
    std::vector<uint8_t> bitmap_;
    uint32_t blockSize_;
    uint32_t numBlocks_;
    uint32_t freeCount_;
    bool isOpen_;
    std::string lastError_;
};

#endif
