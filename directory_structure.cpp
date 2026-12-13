#include <iostream>
#include <string>
#include <vector>

using namespace std;

class File {
private:
    string name;
    int size_file;
    vector<int> blocks;
    bool isDeleted;

public:
    File() : name(""), size_file(0), isDeleted(true) {}

    static bool createFile(const string& fileName,
                           int fileSize,
                           int blockSize,
                           vector<int>& freeBlocksPool,
                           vector<File>& files,
                           string& msg) {
        if (fileName.empty()) {
            msg = "Error: File name cannot be empty.";
            return false;
        }
        if (fileSize <= 0 || blockSize <= 0) {
            msg = "Error: File size and block size must be positive.";
            return false;
        }

        for (const auto& f : files) {
            if (f.name == fileName && !f.isDeleted) {
                msg = "Error: An active file with name '" + fileName + "' already exists.";
                return false;
            }
        }

        int blocksNeeded = (fileSize + blockSize - 1) / blockSize;

        if (static_cast<int>(freeBlocksPool.size()) < blocksNeeded) {
            msg = "Error: Not enough free blocks to create '" + fileName + "'.";
            return false;
        }

        File newFile;
        newFile.name = fileName;
        newFile.size_file = fileSize;
        newFile.isDeleted = false;

        for (int i = 0; i < blocksNeeded; ++i) {
            newFile.blocks.push_back(freeBlocksPool.back());
            freeBlocksPool.pop_back();
        }

        files.push_back(newFile);
        msg = "Success: File '" + fileName + "' created (" +
              to_string(blocksNeeded) + " blocks).";
        return true;
    }

    bool deleteFile(vector<int>& freeBlocksPool, string& msg) {
        if (isDeleted) {
            msg = "Error: File '" + name + "' is already deleted.";
            return false;
        }

        for (int b : blocks) {
            freeBlocksPool.push_back(b);
        }

        blocks.clear();
        size_file = 0;
        isDeleted = true;

        msg = "Success: File '" + name + "' deleted and its blocks were freed.";
        return true;
    }

    string getName() const {
        return name;
    }

    int getSizeFile() const {
        return size_file;
    }

    vector<int> getBlocks() const {
        return blocks;
    }

    bool getIsDeleted() const {
        return isDeleted;
    }

    void printInfo() const {
        cout << "File: " << name
             << " | Size: " << size_file << " bytes"
             << " | Status: " << (isDeleted ? "Deleted" : "Active")
             << " | Blocks: ";
        if (blocks.empty()) {
            cout << "None";
        } else {
            for (size_t i = 0; i < blocks.size(); ++i) {
                cout << blocks[i];
                if (i + 1 < blocks.size()) {
                    cout << " ";
                }
            }
        }
        cout << endl;
    }
};

int main() {
    const int BLOCK_SIZE = 64;
    vector<File> files;
    vector<int> freeBlocksPool = {0, 1, 2, 3, 4, 5, 6, 7};
    string msg;

    if (File::createFile("notes.txt", 150, BLOCK_SIZE, freeBlocksPool, files, msg)) {
        cout << msg << endl;
    } else {
        cout << msg << endl;
        return 1;
    }

    files.back().printInfo();
    cout << "Remaining free blocks count: " << freeBlocksPool.size() << endl;

    if (files.back().deleteFile(freeBlocksPool, msg)) {
        cout << msg << endl;
    } else {
        cout << msg << endl;
    }

    files.back().printInfo();
    cout << "Remaining free blocks count: " << freeBlocksPool.size() << endl;

    return 0;
}