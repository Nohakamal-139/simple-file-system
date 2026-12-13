#include "VirtualDisk.h"

#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>

static int failures = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (cond) std::cout << "[PASS] " << #cond << "\n";                   \
        else { std::cout << "[FAIL] " << #cond << "  (line " << __LINE__ << ")\n"; ++failures; } \
    } while (0)

int main() {
    const std::string path = "test_disk.dat";
    std::remove(path.c_str());

    VirtualDisk disk(path);

    CHECK(disk.create(16, 64));
    CHECK(disk.totalBlocks() == 16 && disk.blockSize() == 64);
    CHECK(disk.freeBlocks() == 16 && disk.usedBlocks() == 0);

    CHECK(disk.allocateBlock() == 0);
    CHECK(disk.allocateBlock() == 1);
    CHECK(disk.freeBlocks() == 14);

    std::vector<int> many = disk.allocateBlocks(5);
    CHECK(many.size() == 5 && many[0] == 2 && many[4] == 6);

    CHECK(disk.allocateBlocks(100).empty());
    CHECK(disk.freeBlocks() == 9);

    CHECK(disk.freeBlock(1));
    CHECK(!disk.freeBlock(1));
    CHECK(!disk.freeBlock(99));
    CHECK(disk.allocateBlock() == 1);

    const char msg[] = "Hello Block!";
    CHECK(disk.writeBlock(0, msg, std::strlen(msg)));
    std::vector<char> buf;
    CHECK(disk.readBlock(0, buf));
    CHECK(buf.size() == 64 && std::strncmp(buf.data(), msg, std::strlen(msg)) == 0);
    CHECK(buf[63] == 0);
    CHECK(!disk.writeBlock(15, msg, 5));
    CHECK(!disk.readBlock(15, buf));
    std::string big(65, 'x');
    CHECK(!disk.writeBlock(0, big.data(), big.size()));

    CHECK(disk.freeBlock(0));
    CHECK(disk.allocateBlock() == 0);
    CHECK(disk.readBlock(0, buf) && buf[0] == 0);
    CHECK(disk.writeBlock(0, msg, std::strlen(msg)));

    std::string before = disk.bitmapString();
    disk.close();
    CHECK(!disk.isOpen());
    CHECK(disk.open());
    CHECK(disk.bitmapString() == before);
    CHECK(disk.readBlock(0, buf) && std::strncmp(buf.data(), msg, std::strlen(msg)) == 0);

    while (disk.allocateBlock() >= 0) {}
    CHECK(disk.freeBlocks() == 0);
    CHECK(disk.allocateBlock() == -1);

    CHECK(disk.exportJSON("disk_state.json"));
    std::cout << "\n" << disk.toJSON() << "\n";
    disk.printStatus();

    VirtualDisk bad("not_a_disk.txt");
    { FILE* f = std::fopen("not_a_disk.txt", "w"); std::fputs("hello", f); std::fclose(f); }
    CHECK(!bad.open());

    std::remove(path.c_str());
    std::remove("not_a_disk.txt");
    std::remove("disk_state.json");

    std::cout << (failures == 0 ? "\nALL TESTS PASSED\n" : "\nSOME TESTS FAILED\n");
    return failures == 0 ? 0 : 1;
}
