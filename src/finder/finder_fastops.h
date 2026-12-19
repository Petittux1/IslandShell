#pragma once

#include "finder_shell.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace finder {

enum class UndoActionKind {
    Rename,
    BulkRename,
    Move,
    Copy,
    CreateItem,
};

struct UndoRecord {
    UndoActionKind kind = UndoActionKind::Rename;
    // For Rename/BulkRename/Move/Copy: {fromPath, toPath}
    // For CreateItem: {L"", createdPath}
    std::vector<std::pair<std::wstring, std::wstring>> pairs;
};

class UndoManager {
public:
    void Push(UndoRecord rec);
    bool CanUndo() const { return !m_undoStack.empty(); }
    bool CanRedo() const { return !m_redoStack.empty(); }
    bool Undo(HWND owner);
    bool Redo(HWND owner);
    void Clear();

private:
    static constexpr size_t kMaxRecords = 64;
    std::vector<UndoRecord> m_undoStack;
    std::vector<UndoRecord> m_redoStack;
};

// Parallel CopyFile2 / same-volume instant rename engine with SHFileOperationW fallback
// for reparse points, access denied, sharing violations, or UAC prompts.
bool FastCopyOrMove(HWND owner,
                    const std::vector<std::wstring>& srcPaths,
                    const std::wstring& destDir,
                    bool move,
                    std::vector<std::pair<std::wstring, std::wstring>>* outOps = nullptr);

// Parallel permanent delete (DeleteFileW + bottom-up RemoveDirectoryW).
// Never traverses directory reparse points (junctions/symlinks).
// Prompts once when owner != nullptr; falls back to SHFileOperationW on locked items.
bool FastPermanentDelete(HWND owner, const std::vector<std::wstring>& paths);

struct FolderSizeResult {
    uint64_t totalBytes = 0;
    uint64_t fileCount = 0;
    uint64_t dirCount = 0;
    bool cancelled = false;
};

// Fast parallel recursive directory size calculation (skips reparse-point dirs).
FolderSizeResult CalculateFolderSize(const std::wstring& dirPath,
                                     const std::atomic<uint64_t>* cancelGen = nullptr,
                                     uint64_t expectedGen = 0);

struct BulkRenameOptions {
    std::wstring findText;
    std::wstring replaceText;
    bool caseSensitive = false;
    std::wstring prefix;
    std::wstring suffix;
    bool addNumbering = false;
    int startNumber = 1;
    int padWidth = 2;
    bool keepExtension = true;
};

// Computes target filenames for a batch of items (pure function, safe to unit-test).
std::vector<std::wstring> ComputeBulkRenamePreview(const std::vector<FinderItem>& items,
                                                   const BulkRenameOptions& opts);

// Executes a batch rename with two-phase temp renaming so cycles like a<->b succeed.
bool ExecuteBulkRename(HWND owner,
                       const std::vector<FinderItem>& items,
                       const std::vector<std::wstring>& newNames,
                       std::vector<std::pair<std::wstring, std::wstring>>& outExecutedPairs);

// Opens a dark-themed Win32 modal dialog for bulk renaming selected items.
// Returns true if user applied changes and at least one item was renamed.
bool ShowBulkRenameDialog(HWND owner,
                          const std::vector<FinderItem>& items,
                          std::vector<std::pair<std::wstring, std::wstring>>& outExecutedPairs);

}  // namespace finder
