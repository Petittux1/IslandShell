#pragma once

#include <windows.h>
#include <atomic>
#include <cstdint>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace usnindex {

struct SearchHit {
    std::wstring name;
    std::wstring dir;
    std::wstring fullPath;
    uint64_t sizeBytes = 0;
    FILETIME mtime{};
    bool isDir = false;
    int score = 0;
};

struct VolumeCursor {
    wchar_t letter = 0;
    uint64_t journalId = 0;
    int64_t nextUsn = 0;
};

struct IndexEntry {
    uint32_t dirIdx = 0;
    uint32_t nameOff = 0;
    uint16_t nameLen = 0;
    uint16_t flags = 0;  // bit 0: isDir, bit 1: isHidden
    uint64_t sizeBytes = 0;
    FILETIME mtime{};
};

struct UsnSyncStats {
    bool volumeOpened = false;
    bool queryOk = false;
    bool readOk = false;
    DWORD lastError = 0;
    size_t recordsSeen = 0;
    size_t changedDirs = 0;
    size_t reindexedEntries = 0;
};

class NameIndex {
public:
    NameIndex() = default;

    // Loads existing index file (if any) and launches a one-shot background USN delta
    // sync or initial crawl at THREAD_MODE_BACKGROUND_BEGIN. Thread exits when done.
    void EnsureStartedAsync();

    // Schedules a lightweight non-blocking USN delta sync if the index hasn't been
    // synced within minIntervalMs.
    void TriggerRefreshIfStale(uint64_t minIntervalMs = 30000);

    bool IsReady() const;
    size_t EntryCount() const;
    size_t DirCount() const;

    // Fast in-memory multi-word substring search.
    // If scopePrefix is non-empty, only entries under that directory tree are returned.
    std::vector<SearchHit> Search(const std::wstring& query,
                                  const std::wstring& scopePrefix = L"",
                                  const volatile LONG* cancelGen = nullptr,
                                  LONG expectedGen = 0,
                                  size_t maxHits = 60,
                                  bool includeHidden = false) const;

    // Persistence helpers
    bool LoadFromFile(const std::wstring& filePath);
    bool SaveToFile(const std::wstring& filePath) const;

    // Builds an index synchronously from explicit roots (used by background worker & tests).
    void BuildFromRoots(const std::vector<std::wstring>& roots,
                        bool skipNoisySystemDirs = true,
                        size_t maxEntries = 2000000);

    // Queries the unprivileged NTFS USN journal for a volume (e.g. L'C') and records cursor.
    static bool QueryVolumeUsnCursor(wchar_t driveLetter, VolumeCursor& outCursor, DWORD* outErr = nullptr);

    // Performs an unprivileged USN delta read starting from cursor.nextUsn and re-enumerates
    // any changed parent directories that belong to this index (or match optional scopePrefix).
    UsnSyncStats SyncVolumeUsnDelta(wchar_t driveLetter,
                                    const std::wstring& scopePrefix = L"",
                                    bool onlyExistingDirsOrScope = true);

    void SetIndexPathOverride(const std::wstring& path);
    std::wstring GetIndexFilePath() const;

private:
    struct IndexData {
        std::vector<VolumeCursor> cursors;
        std::vector<std::wstring> dirs;
        std::vector<std::wstring> lowerDirs;
        std::vector<IndexEntry> entries;
        std::wstring namePool;
        std::wstring lowerNamePool;
    };

    void RunBackgroundUpdate();
    static bool IsNoisyDirName(const std::wstring& lowName);
    static void AddDirEntries(IndexData& data,
                              std::unordered_map<std::wstring, uint32_t>& dirMap,
                              const std::wstring& dirPath,
                              bool skipNoisy,
                              size_t maxEntries,
                              std::vector<std::wstring>* outSubDirs);

    mutable std::shared_mutex m_mu;
    IndexData m_data;
    std::atomic<bool> m_ready{false};
    std::atomic<bool> m_started{false};
    std::atomic<bool> m_syncing{false};
    std::atomic<uint64_t> m_lastSyncTickMs{0};
    std::wstring m_pathOverride;
};

NameIndex& GlobalIndex();

}  // namespace usnindex
