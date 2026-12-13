/**
 * Storage test suite
 */
#include <SDL3/SDL.h>
#include <SDL3/SDL_test.h>
#include "testautomation_suites.h"

#define STORAGE_TEST_ROOT "testautomation_storage"

static const char StorageTestData[] = "SDL storage test data";

static SDL_Storage *storage = NULL;

static void RemoveStorageTestFiles(void)
{
    // Ignore errors, the files may not exist
    SDL_RemoveStoragePath(storage, "save.sav");
    SDL_RemoveStoragePath(storage, "copy.sav");
    SDL_RemoveStoragePath(storage, "saves/slot1.sav");
    SDL_RemoveStoragePath(storage, "saves/renamed.sav");
    SDL_RemoveStoragePath(storage, "saves/.hidden");
    SDL_RemoveStoragePath(storage, "saves/a..b");
    SDL_RemoveStoragePath(storage, "saves");
}

static void SDLCALL StorageSetUp(void **arg)
{
    SDL_CreateDirectory(STORAGE_TEST_ROOT);

    storage = SDL_OpenFileStorage(STORAGE_TEST_ROOT);
    SDLTest_AssertCheck(storage != NULL, "Verify SDL_OpenFileStorage(\"%s\") returned non NULL storage", STORAGE_TEST_ROOT);
    if (!storage) {
        return;
    }

    RemoveStorageTestFiles();
}

static void SDLCALL StorageTearDown(void *arg)
{
    if (storage) {
        RemoveStorageTestFiles();
        SDL_CloseStorage(storage);
        storage = NULL;
    }
    SDL_RemovePath(STORAGE_TEST_ROOT);
}

static bool WriteTestFile(const char *path)
{
    bool result = SDL_WriteStorageFile(storage, path, StorageTestData, sizeof(StorageTestData));
    SDLTest_AssertCheck(result, "Verify SDL_WriteStorageFile(\"%s\") succeeded: %s", path, result ? "" : SDL_GetError());
    return result;
}

static void CheckTestFile(const char *path)
{
    char data[sizeof(StorageTestData)];
    Uint64 length = 0;
    bool result;

    result = SDL_GetStorageFileSize(storage, path, &length);
    SDLTest_AssertCheck(result, "Verify SDL_GetStorageFileSize(\"%s\") succeeded: %s", path, result ? "" : SDL_GetError());
    SDLTest_AssertCheck(length == sizeof(StorageTestData), "Verify size of \"%s\", expected %d, got %d", path, (int)sizeof(StorageTestData), (int)length);

    SDL_zeroa(data);
    result = SDL_ReadStorageFile(storage, path, data, sizeof(data));
    SDLTest_AssertCheck(result, "Verify SDL_ReadStorageFile(\"%s\") succeeded: %s", path, result ? "" : SDL_GetError());
    SDLTest_AssertCheck(SDL_memcmp(data, StorageTestData, sizeof(data)) == 0, "Verify contents of \"%s\"", path);
}

static void CheckPathType(const char *path, SDL_PathType expected)
{
    SDL_PathInfo info;
    bool result = SDL_GetStoragePathInfo(storage, path, &info);
    SDLTest_AssertCheck(result, "Verify SDL_GetStoragePathInfo(\"%s\") succeeded: %s", path, result ? "" : SDL_GetError());
    SDLTest_AssertCheck(info.type == expected, "Verify type of \"%s\", expected %d, got %d", path, expected, info.type);
}

static void CheckPathMissing(const char *path)
{
    bool result = SDL_GetStoragePathInfo(storage, path, NULL);
    SDLTest_AssertCheck(!result, "Verify SDL_GetStoragePathInfo(\"%s\") failed", path);
}

/**
 * Test path separator handling in storage
 */
static int SDLCALL storage_testSeparators(void *arg)
{
    bool result;

    if (!storage) {
        return TEST_ABORTED;
    }

    if (!WriteTestFile("/save.sav")) {
        return TEST_ABORTED;
    }
    CheckTestFile("save.sav");
    CheckTestFile("/save.sav");
    CheckTestFile("//save.sav");

    result = SDL_CreateStorageDirectory(storage, "/saves/");
    SDLTest_AssertCheck(result, "Verify SDL_CreateStorageDirectory(\"/saves/\") succeeded: %s", result ? "" : SDL_GetError());
    CheckPathType("saves", SDL_PATHTYPE_DIRECTORY);
    CheckPathType("saves/", SDL_PATHTYPE_DIRECTORY);
    CheckPathType("/saves", SDL_PATHTYPE_DIRECTORY);

    if (!WriteTestFile("saves//slot1.sav")) {
        return TEST_ABORTED;
    }
    CheckTestFile("saves/slot1.sav");
    CheckTestFile("/saves/slot1.sav");
    CheckTestFile("//saves//slot1.sav");

    result = SDL_CopyStorageFile(storage, "/save.sav", "//copy.sav");
    SDLTest_AssertCheck(result, "Verify SDL_CopyStorageFile(\"/save.sav\", \"//copy.sav\") succeeded: %s", result ? "" : SDL_GetError());
    CheckTestFile("copy.sav");

    result = SDL_RenameStoragePath(storage, "/copy.sav", "/saves//renamed.sav");
    SDLTest_AssertCheck(result, "Verify SDL_RenameStoragePath(\"/copy.sav\", \"/saves//renamed.sav\") succeeded: %s", result ? "" : SDL_GetError());
    CheckPathMissing("copy.sav");
    CheckTestFile("saves/renamed.sav");

    result = SDL_RemoveStoragePath(storage, "//saves/renamed.sav");
    SDLTest_AssertCheck(result, "Verify SDL_RemoveStoragePath(\"//saves/renamed.sav\") succeeded: %s", result ? "" : SDL_GetError());
    CheckPathMissing("saves/renamed.sav");

    return TEST_COMPLETED;
}

/**
 * Test relative paths in storage
 */
static int SDLCALL storage_testRelativePaths(void *arg)
{
    static const char *invalid_paths[] = {
        ".",
        "..",
        "/.",
        "/..",
        "./save.sav",
        "../save.sav",
        "/../save.sav",
        "saves/.",
        "saves/..",
        "saves/./slot1.sav",
        "saves/../save.sav",
        "saves//../save.sav",
        "saves\\slot1.sav",
    };
    char data[sizeof(StorageTestData)];
    int i;
    bool result;

    if (!storage) {
        return TEST_ABORTED;
    }

    for (i = 0; i < (int)SDL_arraysize(invalid_paths); ++i) {
        const char *path = invalid_paths[i];

        result = SDL_WriteStorageFile(storage, path, StorageTestData, sizeof(StorageTestData));
        SDLTest_AssertCheck(!result, "Verify SDL_WriteStorageFile(\"%s\") failed", path);

        result = SDL_ReadStorageFile(storage, path, data, sizeof(data));
        SDLTest_AssertCheck(!result, "Verify SDL_ReadStorageFile(\"%s\") failed", path);

        result = SDL_GetStoragePathInfo(storage, path, NULL);
        SDLTest_AssertCheck(!result, "Verify SDL_GetStoragePathInfo(\"%s\") failed", path);

        result = SDL_EnumerateStorageDirectory(storage, path, NULL, NULL);
        SDLTest_AssertCheck(!result, "Verify SDL_EnumerateStorageDirectory(\"%s\") failed", path);
    }

    result = SDL_CreateStorageDirectory(storage, "saves");
    SDLTest_AssertCheck(result, "Verify SDL_CreateStorageDirectory(\"saves\") succeeded: %s", result ? "" : SDL_GetError());
    if (WriteTestFile("saves/.hidden")) {
        CheckTestFile("saves/.hidden");
    }
    if (WriteTestFile("saves/a..b")) {
        CheckTestFile("saves/a..b");
    }

    return TEST_COMPLETED;
}

typedef struct StorageEnumerateData
{
    const char *expected_dirname;
    const char *expected_fname;
    int found;
    bool dirname_valid;
} StorageEnumerateData;

static SDL_EnumerationResult SDLCALL StorageEnumerateCallback(void *userdata, const char *dirname, const char *fname)
{
    StorageEnumerateData *data = (StorageEnumerateData *)userdata;

    if (SDL_strcmp(dirname, data->expected_dirname) != 0) {
        SDLTest_LogError("Unexpected directory name \"%s\", expected \"%s\"", dirname, data->expected_dirname);
        data->dirname_valid = false;
    }
    if (SDL_strcmp(fname, data->expected_fname) == 0) {
        ++data->found;
    }
    return SDL_ENUM_CONTINUE;
}

static void CheckEnumerate(const char *path, const char *expected_dirname, const char *expected_fname)
{
    StorageEnumerateData data;
    bool result;

    SDL_zero(data);
    data.expected_dirname = expected_dirname;
    data.expected_fname = expected_fname;
    data.dirname_valid = true;

    result = SDL_EnumerateStorageDirectory(storage, path, StorageEnumerateCallback, &data);
    SDLTest_AssertCheck(result, "Verify SDL_EnumerateStorageDirectory(\"%s\") succeeded: %s", path ? path : "(null)", result ? "" : SDL_GetError());
    SDLTest_AssertCheck(data.dirname_valid, "Verify directory name for \"%s\" is \"%s\"", path ? path : "(null)", expected_dirname);
    SDLTest_AssertCheck(data.found == 1, "Verify \"%s\" was found once in \"%s\", got %d", expected_fname, path ? path : "(null)", data.found);
}

/**
 * Test storage directory enumeration
 */
static int SDLCALL storage_testEnumerate(void *arg)
{
    char **files;
    int count = 0;
    bool result;

    if (!storage) {
        return TEST_ABORTED;
    }

    if (!WriteTestFile("save.sav")) {
        return TEST_ABORTED;
    }
    result = SDL_CreateStorageDirectory(storage, "saves");
    SDLTest_AssertCheck(result, "Verify SDL_CreateStorageDirectory(\"saves\") succeeded: %s", result ? "" : SDL_GetError());
    if (!WriteTestFile("saves/slot1.sav")) {
        return TEST_ABORTED;
    }

    CheckEnumerate(NULL, "", "save.sav");
    CheckEnumerate("", "", "save.sav");
    CheckEnumerate("/", "", "save.sav");
    CheckEnumerate("//", "", "save.sav");
    CheckEnumerate(NULL, "", "saves");

    CheckEnumerate("saves", "saves/", "slot1.sav");
    CheckEnumerate("saves/", "saves/", "slot1.sav");
    CheckEnumerate("/saves", "saves/", "slot1.sav");
    CheckEnumerate("/saves/", "saves/", "slot1.sav");

    files = SDL_GlobStorageDirectory(storage, "/", "*.sav", 0, &count);
    SDLTest_AssertCheck(files != NULL, "Verify SDL_GlobStorageDirectory(\"/\", \"*.sav\") succeeded: %s", files ? "" : SDL_GetError());
    if (files) {
        SDLTest_AssertCheck(count == 1, "Verify glob count, expected 1, got %d", count);
        if (count == 1) {
            SDLTest_AssertCheck(SDL_strcmp(files[0], "save.sav") == 0, "Verify glob result, expected \"save.sav\", got \"%s\"", files[0]);
        }
        SDL_free(files);
    }

    return TEST_COMPLETED;
}

/* ================= Test References ================== */

static const SDLTest_TestCaseReference storageTest1 = {
    storage_testSeparators, "storage_testSeparators", "Test path separator handling in storage", TEST_ENABLED
};

static const SDLTest_TestCaseReference storageTest2 = {
    storage_testRelativePaths, "storage_testRelativePaths", "Test relative paths in storage", TEST_ENABLED
};

static const SDLTest_TestCaseReference storageTest3 = {
    storage_testEnumerate, "storage_testEnumerate", "Test storage directory enumeration", TEST_ENABLED
};

static const SDLTest_TestCaseReference *storageTests[] = {
    &storageTest1, &storageTest2, &storageTest3, NULL
};

SDLTest_TestSuiteReference storageTestSuite = {
    "Storage",
    StorageSetUp,
    storageTests,
    StorageTearDown
};
