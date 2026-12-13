#include <iostream>
#include <vector>
#include <memory>
#include <string>
#include <algorithm>

using namespace std;

class Node {
public:
    string name;
    bool isDirectory;
    vector<unique_ptr<Node>> children;

    Node(string n, bool dir) {
        name = n;
        isDirectory = dir;
    }
};

class Directory {
private:
    unique_ptr<Node> root;

    vector<string> splitPath(string path) {
        vector<string> parts;
        string part = "";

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

        if (!part.empty()) {
            parts.push_back(part);
        }

        return parts;
    }

    Node* findDirectory(string path) {
        Node* current = root.get();

        vector<string> parts = splitPath(path);

        for (string part : parts) {
            Node* next = nullptr;

            for (auto& child : current->children) {
                if (child->name == part &&
                    child->isDirectory) {
                    next = child.get();
                    break;
                }
            }

            if (next == nullptr) {
                return nullptr;
            }

            current = next;
        }

        return current;
    }

    void printTree(Node* node, int level) {
        for (int i = 0; i < level; i++) {
            cout << "    ";
        }

        if (node == root.get()) {
            cout << "[ROOT] ";
        } else if (node->isDirectory) {
            cout << "[DIR]  ";
        } else {
            cout << "[FILE] ";
        }

        cout << node->name << endl;

        for (auto& child : node->children) {
            printTree(child.get(), level + 1);
        }
    }

public:
    Directory() {
        root = make_unique<Node>("/", true);
    }

    bool createDirectory(string parentPath, string name) {
        if (name.empty() || name.find('/') != string::npos) {
            return false;
        }

        Node* parent = findDirectory(parentPath);

        if (parent == nullptr) {
            return false;
        }

        for (auto& child : parent->children) {
            if (child->name == name) {
                return false;
            }
        }

        parent->children.push_back(
            make_unique<Node>(name, true)
        );

        return true;
    }

    bool addFile(string parentPath, string fileName) {
        if (fileName.empty() ||
            fileName.find('/') != string::npos) {
            return false;
        }

        Node* parent = findDirectory(parentPath);

        if (parent == nullptr) {
            return false;
        }

        for (auto& child : parent->children) {
            if (child->name == fileName) {
                return false;
            }
        }

        parent->children.push_back(
            make_unique<Node>(fileName, false)
        );

        return true;
    }

    bool deleteEntry(string path) {
        vector<string> parts = splitPath(path);

        if (parts.empty()) {
            return false;
        }

        string name = parts.back();
        parts.pop_back();

        string parentPath = "";

        for (string part : parts) {
            parentPath += "/" + part;
        }

        Node* parent = findDirectory(parentPath);

        if (parent == nullptr) {
            return false;
        }

        auto& children = parent->children;

        for (auto it = children.begin();
             it != children.end(); it++) {

            if ((*it)->name == name) {
                children.erase(it);
                return true;
            }
        }

        return false;
    }

    void displayTree() {
        printTree(root.get(), 0);
    }
};

int main() {

    Directory fileSystem;

    fileSystem.createDirectory("/", "Documents");
    fileSystem.createDirectory("/", "Projects");

    fileSystem.createDirectory("/Projects", "Cpp");

    fileSystem.addFile("/Documents", "lecture.txt");
    fileSystem.addFile("/Documents", "notes.txt");

    fileSystem.addFile("/Projects/Cpp", "main.cpp");
    fileSystem.addFile("/", "readme.txt");

    cout << "File System Structure:" << endl;
    fileSystem.displayTree();

    cout << "\nDeleting notes.txt..." << endl;

    if (fileSystem.deleteEntry("/Documents/notes.txt")) {
        cout << "File deleted successfully!" << endl;
    } else {
        cout << "File not found!" << endl;
    }

    cout << "\nUpdated File System:" << endl;
    fileSystem.displayTree();

    return 0;
}