#include <iostream>
#include <vector>
#include <string>
using namespace std;

const int BLOCK_SIZE = 4;


// Write Function
bool writeFile(string content, vector<string>& disk,
               vector<int> blockIDs, int& fileSize)
{
    int neededBlocks =
        (content.length() + BLOCK_SIZE - 1) / BLOCK_SIZE;

    // Check if enough block IDs are provided
    if (blockIDs.size() < neededBlocks)
    {
        cout << "Error: Not enough blocks!\n";
        return false;
    }

    // Check block IDs and availability
    for (int i = 0; i < neededBlocks; i++)
    {
        if (blockIDs[i] < 0 || blockIDs[i] >= disk.size())
        {
            cout << "Error: Invalid block ID!\n";
            return false;
        }

        // Check duplicate IDs
        for (int j = i + 1; j < neededBlocks; j++)
        {
            if (blockIDs[i] == blockIDs[j])
            {
                cout << "Error: Duplicate block ID!\n";
                return false;
            }
        }

        // Check if block is already occupied
        if (!disk[blockIDs[i]].empty())
        {
            cout << "Error: Block is already occupied!\n";
            return false;
        }
    }

    // Store data in blocks
    int position = 0;

    for (int i = 0; i < neededBlocks; i++)
    {
        disk[blockIDs[i]] =
            content.substr(position, BLOCK_SIZE);

        position += BLOCK_SIZE;
    }

    fileSize = content.length();

    cout << "File written successfully!\n";
    return true;
}


// Read Function
string readFile(vector<string>& disk,
                vector<int> blockIDs, int fileSize)
{
    string content = "";

    if (fileSize < 0)
    {
        cout << "Error: Invalid file size!\n";
        return "";
    }

    int neededBlocks =
        (fileSize + BLOCK_SIZE - 1) / BLOCK_SIZE;

    // Check number of block IDs
    if (blockIDs.size() < neededBlocks)
    {
        cout << "Error: Not enough blocks to read!\n";
        return "";
    }

    // Read blocks in order
    for (int i = 0; i < neededBlocks; i++)
    {
        if (blockIDs[i] < 0 || blockIDs[i] >= disk.size()
            || disk[blockIDs[i]].empty())
        {
            cout << "Error: Cannot read file!\n";
            return "";
        }

        content += disk[blockIDs[i]];
    }

    // Return original file size
    content = content.substr(0, fileSize);

    return content;
}


int main()
{
    vector<string> disk(10);

    vector<int> fileBlocks = {2, 7};

    int fileSize = 0;

    string data = "COMPUTER";

    bool success = writeFile(data, disk, fileBlocks, fileSize);

    if (success)
    {
        string result = readFile(disk, fileBlocks, fileSize);

        cout << "File content: " << result << endl;
    }

    return 0;
}