#include "managers/FileManager.h"

FileManager::FileManager()
{
}

String FileManager::loadFileContents(const char *name)
{
    File file = SPIFFS.open(name, "r");
    if (!file)
    {
        Log.errorln("Failed to open file for reading");
        return "";
    }

    String contents = file.readString();
    file.close();
    return contents;
}

String FileManager::fileContentsOpen(const char *name)
{
    start();
    String contents = loadFileContents(name);
    end();
    return contents;
}

bool FileManager::running()
{
    return isRunning;
}

bool FileManager::start()
{
    if (isRunning)
    {
        return true;
    }

    // Never format it: there is nothing to read in an empty one, and the record of
    // this board (OwnRecord.h) lies at its end.
    if (!SPIFFS.begin(false))
    {
        Log.errorln("Failed to initialize SPIFFS");
        return false;
    }
    isRunning = true;
    return true;
}

void FileManager::end()
{
    if (!isRunning)
    {
        return;
    }
    isRunning = false;
    SPIFFS.end();
}