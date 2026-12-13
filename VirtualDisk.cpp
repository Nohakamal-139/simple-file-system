#include "VirtualDisk.h"

#include <cstring>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace {
const char MAGIC[8] = {'V', 'D', 'I', 'S', 'K', '0', '0', '1'};
const std::streamoff HEADER_SIZE = 16;
}

VirtualDisk::VirtualDisk(const std::string& path)
    : path_(path), blockSize_(0), numBlocks_(0), freeCount_(0), isOpen_(false) {}

VirtualDisk::~VirtualDisk() { close(); }

bool VirtualDisk::create(uint32_t numBlocks, uint32_t blockSize) {
    close();
    if (numBlocks == 0 || blockSize == 0) {
        lastError_ = "numBlocks and blockSize must be greater than 0";
        return false;
    }
    {
        std::ofstream out(path_, std::ios::binary | std::ios::trunc);
        if (!out) {
            lastError_ = "Cannot create file: " + path_;
            return false;
        }
        out.write(MAGIC, 8);
        out.write(reinterpret_cast<const char*>(&blockSize), 4);
        out.write(reinterpret_cast<const char*>(&numBlocks), 4);

        std::vector<char> bitmapZeros(numBlocks, 0);
        out.write(bitmapZeros.data(), numBlocks);

        std::vector<char> zeroBlock(blockSize, 0);
        for (uint32_t i = 0; i < numBlocks; ++i) out.write(zeroBlock.data(), blockSize);

        if (!out) {
            lastError_ = "Failed while writing the disk file";
            return false;
        }
    }
    return open();
}

bool VirtualDisk::open() {
    close();
    file_.open(path_, std::ios::in | std::ios::out | std::ios::binary);
    if (!file_) {
        lastError_ = "Cannot open file: " + path_;
        return false;
    }

    char magic[8] = {0};
    uint32_t bs = 0, nb = 0;
    file_.read(magic, 8);
    file_.read(reinterpret_cast<char*>(&bs), 4);
    file_.read(reinterpret_cast<char*>(&nb), 4);
    if (!file_ || std::memcmp(magic, MAGIC, 8) != 0 || bs == 0 || nb == 0) {
        lastError_ = "File is not a valid virtual disk";
        file_.close();
        file_.clear();
        return false;
    }

    bitmap_.assign(nb, 0);
    file_.read(reinterpret_cast<char*>(bitmap_.data()), nb);
    if (!file_) {
        lastError_ = "Virtual disk file is truncated";
        file_.close();
        file_.clear();
        return false;
    }

    blockSize_ = bs;
    numBlocks_ = nb;
    freeCount_ = 0;
    for (uint8_t b : bitmap_)
        if (b == 0) ++freeCount_;
    isOpen_ = true;
    return true;
}

bool VirtualDisk::openOrCreate(uint32_t numBlocks, uint32_t blockSize) {
    if (open()) return true;
    return create(numBlocks, blockSize);
}

void VirtualDisk::close() {
    if (file_.is_open()) file_.close();
    file_.clear();
    isOpen_ = false;
}

int VirtualDisk::allocateBlock() {
    if (!isOpen_) {
        lastError_ = "Disk is not open";
        return -1;
    }
    for (uint32_t i = 0; i < numBlocks_; ++i) {
        if (bitmap_[i] == 0) {
            bitmap_[i] = 1;
            if (!persistBit(static_cast<int>(i))) {
                bitmap_[i] = 0;
                lastError_ = "Failed to save the bitmap";
                return -1;
            }
            --freeCount_;
            return static_cast<int>(i);
        }
    }
    lastError_ = "Disk is full";
    return -1;
}

std::vector<int> VirtualDisk::allocateBlocks(int count) {
    std::vector<int> result;
    if (!isOpen_) {
        lastError_ = "Disk is not open";
        return result;
    }
    if (count <= 0) {
        lastError_ = "count must be greater than 0";
        return result;
    }
    if (static_cast<uint32_t>(count) > freeCount_) {
        lastError_ = "Not enough free blocks";
        return result;
    }
    for (int k = 0; k < count; ++k) {
        int id = allocateBlock();
        if (id < 0) {
            freeBlocks(result);
            result.clear();
            return result;
        }
        result.push_back(id);
    }
    return result;
}

bool VirtualDisk::freeBlock(int blockId) {
    if (!isOpen_) {
        lastError_ = "Disk is not open";
        return false;
    }
    if (!validId(blockId)) {
        lastError_ = "Invalid block number";
        return false;
    }
    if (bitmap_[blockId] == 0) {
        lastError_ = "Block is already free";
        return false;
    }
    std::vector<char> zeros(blockSize_, 0);
    file_.seekp(dataOffset(blockId));
    file_.write(zeros.data(), blockSize_);
    file_.flush();

    bitmap_[blockId] = 0;
    if (!persistBit(blockId)) {
        bitmap_[blockId] = 1;
        lastError_ = "Failed to save the bitmap";
        return false;
    }
    ++freeCount_;
    return true;
}

int VirtualDisk::freeBlocks(const std::vector<int>& blockIds) {
    int freed = 0;
    for (int id : blockIds)
        if (freeBlock(id)) ++freed;
    return freed;
}

bool VirtualDisk::isFree(int blockId) const {
    return validId(blockId) && bitmap_[blockId] == 0;
}

bool VirtualDisk::readBlock(int blockId, std::vector<char>& out) {
    if (!isOpen_) {
        lastError_ = "Disk is not open";
        return false;
    }
    if (!validId(blockId)) {
        lastError_ = "Invalid block number";
        return false;
    }
    if (bitmap_[blockId] == 0) {
        lastError_ = "Cannot read a free block";
        return false;
    }
    out.assign(blockSize_, 0);
    file_.seekg(dataOffset(blockId));
    file_.read(out.data(), blockSize_);
    if (!file_) {
        file_.clear();
        lastError_ = "Read failed";
        return false;
    }
    return true;
}

bool VirtualDisk::writeBlock(int blockId, const char* data, size_t length) {
    if (!isOpen_) {
        lastError_ = "Disk is not open";
        return false;
    }
    if (!validId(blockId)) {
        lastError_ = "Invalid block number";
        return false;
    }
    if (bitmap_[blockId] == 0) {
        lastError_ = "Cannot write to a free block (allocate it first)";
        return false;
    }
    if (length > blockSize_ || (length > 0 && data == nullptr)) {
        lastError_ = "Data is larger than one block";
        return false;
    }
    std::vector<char> buffer(blockSize_, 0);
    if (length > 0) std::memcpy(buffer.data(), data, length);

    file_.seekp(dataOffset(blockId));
    file_.write(buffer.data(), blockSize_);
    file_.flush();
    if (!file_) {
        file_.clear();
        lastError_ = "Write failed";
        return false;
    }
    return true;
}

double VirtualDisk::usagePercent() const {
    if (numBlocks_ == 0) return 0.0;
    return 100.0 * usedBlocks() / numBlocks_;
}

uint32_t VirtualDisk::largestFreeRun() const {
    uint32_t best = 0, run = 0;
    for (uint8_t b : bitmap_) {
        if (b == 0) {
            ++run;
            if (run > best) best = run;
        } else {
            run = 0;
        }
    }
    return best;
}

std::string VirtualDisk::bitmapString() const {
    std::string s;
    s.reserve(bitmap_.size());
    for (uint8_t b : bitmap_) s += (b ? '1' : '0');
    return s;
}

std::string VirtualDisk::toJSON() const {
    std::ostringstream os;
    os << "{\n"
       << "  \"totalBlocks\": " << numBlocks_ << ",\n"
       << "  \"blockSize\": " << blockSize_ << ",\n"
       << "  \"usedBlocks\": " << usedBlocks() << ",\n"
       << "  \"freeBlocks\": " << freeCount_ << ",\n"
       << "  \"usagePercent\": " << std::fixed << std::setprecision(2) << usagePercent() << ",\n"
       << "  \"largestFreeRun\": " << largestFreeRun() << ",\n"
       << "  \"bitmap\": [";
    for (size_t i = 0; i < bitmap_.size(); ++i) {
        if (i) os << ", ";
        os << static_cast<int>(bitmap_[i]);
    }
    os << "]\n}\n";
    return os.str();
}

bool VirtualDisk::exportJSON(const std::string& jsonPath) const {
    std::ofstream out(jsonPath, std::ios::trunc);
    if (!out) return false;
    out << toJSON();
    return static_cast<bool>(out);
}

void VirtualDisk::printStatus() const {
    std::cout << "=== Virtual Disk: " << path_ << " ===\n"
              << "Block size : " << blockSize_ << " bytes\n"
              << "Blocks     : " << numBlocks_ << " (used " << usedBlocks()
              << ", free " << freeCount_ << ")\n"
              << "Usage      : " << std::fixed << std::setprecision(1) << usagePercent() << "%\n"
              << "Bitmap (# = used, . = free):\n";
    for (size_t i = 0; i < bitmap_.size(); ++i) {
        std::cout << (bitmap_[i] ? '#' : '.');
        if ((i + 1) % 32 == 0) std::cout << '\n';
    }
    if (bitmap_.size() % 32 != 0) std::cout << '\n';
}

bool VirtualDisk::validId(int blockId) const {
    return blockId >= 0 && static_cast<uint32_t>(blockId) < numBlocks_;
}

bool VirtualDisk::persistBit(int blockId) {
    file_.seekp(HEADER_SIZE + blockId);
    file_.put(static_cast<char>(bitmap_[blockId]));
    file_.flush();
    if (!file_) {
        file_.clear();
        return false;
    }
    return true;
}

std::streamoff VirtualDisk::dataOffset(int blockId) const {
    return HEADER_SIZE + static_cast<std::streamoff>(numBlocks_) +
           static_cast<std::streamoff>(blockId) * blockSize_;
}
