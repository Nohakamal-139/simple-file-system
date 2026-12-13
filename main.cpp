#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>
#include "VirtualDisk.h"

using namespace std;

const string DISK_PATH = "my_os_disk.dat";
const string META_PATH = "vfs_meta.dat";
const string JSON_PATH = "disk_state.json";
const uint32_t NUM_BLOCKS = 32;
const uint32_t BLOCK_SIZE = 64;

string jsonEscape(const string& s) {
    ostringstream o;
    for (unsigned char c : s) {
        switch (c) {
            case '"':  o << "\\\""; break;
            case '\\': o << "\\\\"; break;
            case '\b': o << "\\b";  break;
            case '\f': o << "\\f";  break;
            case '\n': o << "\\n";  break;
            case '\r': o << "\\r";  break;
            case '\t': o << "\\t";  break;
            default:
                if (c < 0x20) {
                    o << "\\u" << hex << setw(4) << setfill('0') << (int)c << dec;
                } else {
                    o << c;
                }
        }
    }
    return o.str();
}

string readTextFile(const string& path) {
    ifstream in(path.c_str(), ios::binary);
    if (!in) return "";
    ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

class Node {
public:
    string name;
    bool isDirectory;
    string permissions;
    vector<unique_ptr<Node>> children;
    vector<int> blockIds;
    int fileSize;

    Node(string n, bool dir, string perms = "")
        : name(n), isDirectory(dir), fileSize(0) {
        permissions = perms.empty() ? (dir ? "755" : "644") : perms;
    }
};

class FileSystem {
private:
    unique_ptr<Node> root;
    VirtualDisk& disk;

    vector<string> splitPath(const string& path) const {
        vector<string> parts;
        string part;
        for (char c : path) {
            if (c == '/') {
                if (!part.empty()) {
                    parts.push_back(part);
                    part.clear();
                }
            } else {
                part += c;
            }
        }
        if (!part.empty()) parts.push_back(part);
        return parts;
    }

    string normalizePath(const string& path) const {
        vector<string> parts = splitPath(path);
        if (parts.empty()) return "/";
        string res;
        for (const string& p : parts) res += "/" + p;
        return res;
    }

    Node* findNode(const string& path) const {
        string norm = normalizePath(path);
        if (norm == "/") return root.get();
        Node* curr = root.get();
        for (const string& part : splitPath(norm)) {
            Node* next = nullptr;
            for (auto& child : curr->children) {
                if (child->name == part) {
                    next = child.get();
                    break;
                }
            }
            if (!next) return nullptr;
            curr = next;
        }
        return curr;
    }

    Node* ensureDirectoryChain(const string& dirPath) {
        string norm = normalizePath(dirPath);
        if (norm == "/") return root.get();
        Node* curr = root.get();
        for (const string& part : splitPath(norm)) {
            Node* next = nullptr;
            for (auto& child : curr->children) {
                if (child->name == part && child->isDirectory) {
                    next = child.get();
                    break;
                }
            }
            if (!next) {
                auto newDir = make_unique<Node>(part, true, "755");
                next = newDir.get();
                curr->children.push_back(move(newDir));
            }
            curr = next;
        }
        return curr;
    }

    void freeSubtreeBlocks(Node* node) {
        if (!node) return;
        if (!node->isDirectory) {
            if (!node->blockIds.empty()) disk.freeBlocks(node->blockIds);
        } else {
            for (auto& ch : node->children) freeSubtreeBlocks(ch.get());
        }
    }

    string readFileFromDisk(const vector<int>& blocks, int size) const {
        if (size <= 0 || blocks.empty()) return "";
        string content;
        content.reserve(size);
        int remaining = size;
        int bs = static_cast<int>(disk.blockSize());
        for (int bId : blocks) {
            vector<char> buf;
            if (!disk.readBlock(bId, buf)) break;
            int take = min(bs, remaining);
            content.append(buf.data(), take);
            remaining -= take;
            if (remaining <= 0) break;
        }
        return content;
    }

    bool writeFileToDisk(const string& content, vector<int>& outBlocks) {
        int size = static_cast<int>(content.size());
        if (size == 0) {
            outBlocks.clear();
            return true;
        }
        int bs = static_cast<int>(disk.blockSize());
        int needed = (size + bs - 1) / bs;
        vector<int> allocated = disk.allocateBlocks(needed);
        if (static_cast<int>(allocated.size()) < needed) {
            return false;
        }
        for (int i = 0; i < needed; ++i) {
            int len = min(bs, size - i * bs);
            if (!disk.writeBlock(allocated[i], content.data() + i * bs, len)) {
                disk.freeBlocks(allocated);
                return false;
            }
        }
        outBlocks = allocated;
        return true;
    }

    void collectMeta(Node* node, const string& currPath,
                     vector<string>& dirs,
                     vector<pair<string, Node*>>& files) const {
        if (node->isDirectory) {
            dirs.push_back(currPath);
            for (auto& ch : node->children) {
                string nextPath = (currPath == "/") ? ("/" + ch->name) : (currPath + "/" + ch->name);
                if (ch->isDirectory) collectMeta(ch.get(), nextPath, dirs, files);
                else files.push_back({currPath, ch.get()});
            }
        }
    }

    void printTreeHelper(Node* node, int level) const {
        for (int i = 0; i < level; ++i) cout << "    ";
        if (node == root.get()) cout << "[ROOT] /\n";
        else if (node->isDirectory) cout << "[DIR]  " << node->name << "\n";
        else {
            cout << "[FILE] " << node->name << " (" << node->fileSize << "B, perms="
                 << node->permissions << ") -> Blocks: [ ";
            for (int b : node->blockIds) cout << b << " ";
            cout << "]\n";
        }
        for (auto& ch : node->children) printTreeHelper(ch.get(), level + 1);
    }

public:
    FileSystem(VirtualDisk& d) : disk(d) {
        root = make_unique<Node>("/", true, "755");
    }

    bool loadMeta() {
        ifstream in(META_PATH.c_str());
        if (!in) return false;
        string header;
        if (!getline(in, header)) return false;
        if (!header.empty() && header.back() == '\r') header.pop_back();
        if (header != "VFS_META_V1") return false;

        root = make_unique<Node>("/", true, "755");
        string line;
        while (getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;

            vector<string> fields;
            stringstream ss(line);
            string item;
            while (getline(ss, item, '|')) fields.push_back(item);

            if (fields.size() >= 2 && fields[0] == "D") {
                ensureDirectoryChain(fields[1]);
            } else if (fields.size() >= 5 && fields[0] == "F") {
                string dirPath = normalizePath(fields[1]);
                string name = fields[2];
                string perms = fields[3];
                int size = stoi(fields[4]);
                vector<int> blocks;
                if (fields.size() >= 6 && !fields[5].empty()) {
                    stringstream bss(fields[5]);
                    string bItem;
                    while (getline(bss, bItem, ',')) {
                        if (!bItem.empty()) blocks.push_back(stoi(bItem));
                    }
                }
                Node* parent = ensureDirectoryChain(dirPath);
                auto fn = make_unique<Node>(name, false, perms);
                fn->fileSize = size;
                fn->blockIds = blocks;
                parent->children.push_back(move(fn));
            }
        }
        return true;
    }

    bool saveMeta() const {
        ofstream out(META_PATH.c_str(), ios::trunc);
        if (!out) return false;
        out << "VFS_META_V1\n";

        vector<string> dirs;
        vector<pair<string, Node*>> files;
        collectMeta(root.get(), "/", dirs, files);

        for (const string& d : dirs) out << "D|" << d << "\n";
        for (const auto& p : files) {
            Node* f = p.second;
            out << "F|" << p.first << "|" << f->name << "|" << f->permissions << "|" << f->fileSize << "|";
            for (size_t i = 0; i < f->blockIds.size(); ++i) {
                if (i > 0) out << ",";
                out << f->blockIds[i];
            }
            out << "\n";
        }
        return true;
    }

    bool exportFullJSON(const string& jsonPath) const {
        ofstream out(jsonPath.c_str(), ios::trunc);
        if (!out) return false;

        vector<string> dirs;
        vector<pair<string, Node*>> files;
        collectMeta(root.get(), "/", dirs, files);

        out << "{\n"
            << "  \"totalBlocks\": " << disk.totalBlocks() << ",\n"
            << "  \"blockSize\": " << disk.blockSize() << ",\n"
            << "  \"usedBlocks\": " << disk.usedBlocks() << ",\n"
            << "  \"freeBlocks\": " << disk.freeBlocks() << ",\n"
            << "  \"usagePercent\": " << fixed << setprecision(2) << disk.usagePercent() << ",\n"
            << "  \"largestFreeRun\": " << disk.largestFreeRun() << ",\n"
            << "  \"bitmap\": [";
        const auto& bm = disk.bitmap();
        for (size_t i = 0; i < bm.size(); ++i) {
            if (i) out << ", ";
            out << static_cast<int>(bm[i]);
        }
        out << "],\n  \"directories\": [";
        for (size_t i = 0; i < dirs.size(); ++i) {
            if (i) out << ", ";
            out << "\"" << jsonEscape(dirs[i]) << "\"";
        }
        out << "],\n  \"files\": [\n";
        for (size_t i = 0; i < files.size(); ++i) {
            const string& fPath = files[i].first;
            Node* f = files[i].second;
            string content = readFileFromDisk(f->blockIds, f->fileSize);

            out << "    {\n"
                << "      \"name\": \"" << jsonEscape(f->name) << "\",\n"
                << "      \"path\": \"" << jsonEscape(fPath) << "\",\n"
                << "      \"content\": \"" << jsonEscape(content) << "\",\n"
                << "      \"size\": " << f->fileSize << ",\n"
                << "      \"permissions\": \"" << jsonEscape(f->permissions) << "\",\n"
                << "      \"blocks\": [";
            for (size_t b = 0; b < f->blockIds.size(); ++b) {
                if (b) out << ", ";
                out << f->blockIds[b];
            }
            out << "]\n    }" << (i + 1 < files.size() ? "," : "") << "\n";
        }
        out << "  ]\n}\n";
        return static_cast<bool>(out);
    }

    bool createDirectory(const string& dirPath, string& err) {
        if (dirPath.find('|') != string::npos) { err = "Invalid character '|' in path."; return false; }
        string norm = normalizePath(dirPath);
        if (findNode(norm)) { err = "Directory already exists."; return false; }
        ensureDirectoryChain(norm);
        return true;
    }

    bool removeDirectory(const string& dirPath, string& err) {
        string norm = normalizePath(dirPath);
        if (norm == "/") { err = "Cannot remove root directory."; return false; }
        vector<string> parts = splitPath(norm);
        string name = parts.back();
        parts.pop_back();
        string parentPath = "/";
        for (size_t i = 0; i < parts.size(); ++i) parentPath += (i ? "/" : "") + parts[i];
        Node* parent = findNode(parentPath);
        if (!parent) { err = "Directory not found."; return false; }

        for (auto it = parent->children.begin(); it != parent->children.end(); ++it) {
            if ((*it)->name == name && (*it)->isDirectory) {
                freeSubtreeBlocks(it->get());
                parent->children.erase(it);
                return true;
            }
        }
        err = "Directory not found.";
        return false;
    }

    bool createFile(const string& dirPath, const string& name, const string& content, const string& perms, string& err) {
        if (name.empty() || name.find('/') != string::npos || name.find('|') != string::npos) {
            err = "Invalid file name.";
            return false;
        }
        string normDir = normalizePath(dirPath);
        Node* parent = findNode(normDir);
        if (!parent || !parent->isDirectory) {
            err = "Directory '" + normDir + "' does not exist.";
            return false;
        }
        for (auto& ch : parent->children) {
            if (ch->name == name) {
                err = "File '" + name + "' already exists in " + normDir + ".";
                return false;
            }
        }
        vector<int> blocks;
        if (!writeFileToDisk(content, blocks)) {
            err = "Disk is full! Not enough free blocks.";
            return false;
        }
        auto fn = make_unique<Node>(name, false, perms);
        fn->fileSize = static_cast<int>(content.size());
        fn->blockIds = blocks;
        parent->children.push_back(move(fn));
        return true;
    }

    bool updateFile(const string& dirPath, const string& name, const string& content, string& err) {
        string normDir = normalizePath(dirPath);
        Node* parent = findNode(normDir);
        if (!parent || !parent->isDirectory) { err = "Directory not found."; return false; }

        Node* target = nullptr;
        for (auto& ch : parent->children) {
            if (ch->name == name && !ch->isDirectory) { target = ch.get(); break; }
        }
        if (!target) { err = "File not found."; return false; }

        int ownerPerm = (target->permissions[0] - '0');
        if ((ownerPerm & 2) == 0) {
            err = "Permission denied: '" + name + "' is Read-Only (chmod u+w required).";
            return false;
        }

        int bs = static_cast<int>(disk.blockSize());
        int needed = content.empty() ? 0 : (static_cast<int>(content.size()) + bs - 1) / bs;
        int availableIfFreed = static_cast<int>(disk.freeBlocks() + target->blockIds.size());
        if (needed > availableIfFreed) {
            err = "Disk is full! Not enough free blocks for updated content.";
            return false;
        }

        disk.freeBlocks(target->blockIds);
        vector<int> newBlocks;
        if (!writeFileToDisk(content, newBlocks)) {
            err = "Failed to write blocks to virtual disk.";
            return false;
        }
        target->blockIds = newBlocks;
        target->fileSize = static_cast<int>(content.size());
        return true;
    }

    bool deleteFile(const string& dirPath, const string& name, string& err) {
        string normDir = normalizePath(dirPath);
        Node* parent = findNode(normDir);
        if (!parent) { err = "Directory not found."; return false; }
        for (auto it = parent->children.begin(); it != parent->children.end(); ++it) {
            if ((*it)->name == name && !(*it)->isDirectory) {
                disk.freeBlocks((*it)->blockIds);
                parent->children.erase(it);
                return true;
            }
        }
        err = "File not found.";
        return false;
    }

    bool chmodFile(const string& dirPath, const string& name, const string& mode, string& err) {
        string normDir = normalizePath(dirPath);
        Node* parent = findNode(normDir);
        if (!parent) { err = "Directory not found."; return false; }
        for (auto& ch : parent->children) {
            if (ch->name == name && !ch->isDirectory) {
                ch->permissions = mode;
                return true;
            }
        }
        err = "File not found.";
        return false;
    }

    bool moveFile(const string& srcDir, const string& srcName, const string& dstDir, const string& dstName, string& err) {
        Node* sParent = findNode(srcDir);
        Node* dParent = findNode(dstDir);
        if (!sParent || !dParent || !dParent->isDirectory) { err = "Source or destination directory not found."; return false; }
        for (auto it = sParent->children.begin(); it != sParent->children.end(); ++it) {
            if ((*it)->name == srcName && !(*it)->isDirectory) {
                for (auto& ch : dParent->children) {
                    if (ch->name == dstName && ch.get() != it->get()) { err = "Destination file already exists."; return false; }
                }
                auto node = move(*it);
                sParent->children.erase(it);
                node->name = dstName;
                dParent->children.push_back(move(node));
                return true;
            }
        }
        err = "Source file not found.";
        return false;
    }

    void seedDemo() {
        string err;
        createDirectory("/Documents", err);
        createDirectory("/Projects", err);
        createDirectory("/Projects/Cpp", err);
        createFile("/Documents", "lecture.txt",
                   "Welcome to Operating Systems File System Project!", "644", err);
        createFile("/Projects/Cpp", "main.cpp",
                   "#include <iostream>\nusing namespace std;\n\nint main() {\n    cout << \"Hello OS!\" << endl;\n    return 0;\n}",
                   "755", err);
    }

    void display() const { printTreeHelper(root.get(), 0); }
};

bool initOrLoad(VirtualDisk& disk, FileSystem& fs, bool forceReset) {
    if (forceReset) {
        disk.close();
        remove(DISK_PATH.c_str());
        remove(META_PATH.c_str());
    }
    bool existed = disk.open();
    if (!existed) {
        if (!disk.create(NUM_BLOCKS, BLOCK_SIZE)) return false;
        fs.seedDemo();
        fs.saveMeta();
        fs.exportFullJSON(JSON_PATH);
        return true;
    }
    if (!fs.loadMeta()) {
        fs.seedDemo();
        fs.saveMeta();
    }
    fs.exportFullJSON(JSON_PATH);
    return true;
}

int main(int argc, char* argv[]) {
    VirtualDisk disk(DISK_PATH);
    FileSystem fs(disk);

    if (argc < 2) {
        if (!initOrLoad(disk, fs, false)) {
            cerr << "Error initializing VirtualDisk.\n";
            return 1;
        }
        cout << "=== C++ Virtual Disk & File System Engine ===\n";
        fs.display();
        cout << "\n";
        disk.printStatus();
        cout << "\n[Success] Synced '" << DISK_PATH << "' -> '" << JSON_PATH << "'\n";
        return 0;
    }

    string cmd = argv[1];
    if (cmd == "reset") {
        if (!initOrLoad(disk, fs, true)) { cerr << "Reset failed.\n"; return 1; }
        return 0;
    }
    if (cmd == "init") {
        if (!initOrLoad(disk, fs, false)) { cerr << "Init failed.\n"; return 1; }
        return 0;
    }

    if (!initOrLoad(disk, fs, false)) {
        cerr << "Failed to open virtual disk.\n";
        return 1;
    }

    string err;
    bool ok = false;

    if (cmd == "mkdir" && argc >= 3) {
        ok = fs.createDirectory(argv[2], err);
    } else if (cmd == "rmdir" && argc >= 3) {
        ok = fs.removeDirectory(argv[2], err);
    } else if (cmd == "create" && argc >= 5) {
        string content = readTextFile(argv[4]);
        string perms = (argc >= 6) ? argv[5] : "644";
        ok = fs.createFile(argv[2], argv[3], content, perms, err);
    } else if (cmd == "update" && argc >= 5) {
        string content = readTextFile(argv[4]);
        ok = fs.updateFile(argv[2], argv[3], content, err);
    } else if (cmd == "delete" && argc >= 4) {
        ok = fs.deleteFile(argv[2], argv[3], err);
    } else if (cmd == "chmod" && argc >= 5) {
        ok = fs.chmodFile(argv[2], argv[3], argv[4], err);
    } else if (cmd == "mvfile" && argc >= 6) {
        ok = fs.moveFile(argv[2], argv[3], argv[4], argv[5], err);
    } else {
        cerr << "Invalid command or arguments.\n";
        return 1;
    }

    if (!ok) {
        cerr << err << "\n";
        return 1;
    }

    fs.saveMeta();
    fs.exportFullJSON(JSON_PATH);
    return 0;
}