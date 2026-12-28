#include "finder_fastops.h"
#include "../mac_i18n.h"
#include "../mac_ui_theme.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>

#include <algorithm>
#include <condition_variable>
#include <cwctype>
#include <deque>
#include <mutex>
#include <queue>
#include <thread>
#include <unordered_set>

namespace finder {
namespace {

std::wstring ToLowerW(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

std::wstring JoinPath(const std::wstring& dir, const std::wstring& child) {
    if (dir.empty()) return child;
    if (dir.back() == L'\\' || dir.back() == L'/') return dir + child;
    return dir + L"\\" + child;
}

std::wstring StripTrailingSlash(std::wstring p) {
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    if (p.size() == 2 && iswalpha(p[0]) && p[1] == L':') p.push_back(L'\\');
    return p;
}

std::wstring BaseNameOf(const std::wstring& p) {
    std::wstring clean = StripTrailingSlash(p);
    size_t sep = clean.find_last_of(L"\\/");
    return (sep == std::wstring::npos) ? clean : clean.substr(sep + 1);
}

std::wstring ParentDirOf(const std::wstring& p) {
    std::wstring clean = StripTrailingSlash(p);
    size_t sep = clean.find_last_of(L"\\/");
    if (sep == std::wstring::npos) return L"";
    if (sep == 2 && clean.size() > 1 && clean[1] == L':') return clean.substr(0, 3);
    return clean.substr(0, sep);
}

void SplitStemExt(const std::wstring& name, bool isDir, std::wstring& stem, std::wstring& ext) {
    if (isDir) {
        stem = name;
        ext.clear();
        return;
    }
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos || dot == 0) {
        stem = name;
        ext.clear();
        return;
    }
    stem = name.substr(0, dot);
    ext = name.substr(dot);
}

std::wstring ToLongWinPath(const std::wstring& p) {
    if (p.empty() || p.rfind(L"\\\\?\\", 0) == 0) return p;
    std::wstring norm = p;
    for (auto& c : norm) {
        if (c == L'/') c = L'\\';
    }
    if (norm.size() < 240) return norm;
    if (norm.rfind(L"\\\\", 0) == 0) {
        return L"\\\\?\\UNC\\" + norm.substr(2);
    }
    return L"\\\\?\\" + norm;
}

std::wstring MakeUniqueDestPath(const std::wstring& destDir,
                                const std::wstring& name,
                                bool isDir,
                                std::unordered_set<std::wstring>& reservedLower) {
    std::wstring cand = JoinPath(destDir, name);
    std::wstring candLow = ToLowerW(cand);
    if (reservedLower.find(candLow) == reservedLower.end() &&
        GetFileAttributesW(ToLongWinPath(cand).c_str()) == INVALID_FILE_ATTRIBUTES) {
        reservedLower.insert(candLow);
        return cand;
    }

    std::wstring stem, ext;
    SplitStemExt(name, isDir, stem, ext);
    for (int i = 2; i < 10000; i++) {
        cand = JoinPath(destDir, stem + L" (" + std::to_wstring(i) + L")" + ext);
        candLow = ToLowerW(cand);
        if (reservedLower.find(candLow) == reservedLower.end() &&
            GetFileAttributesW(ToLongWinPath(cand).c_str()) == INVALID_FILE_ATTRIBUTES) {
            reservedLower.insert(candLow);
            return cand;
        }
    }
    cand = JoinPath(destDir, stem + L"_" + std::to_wstring(GetTickCount64()) + ext);
    reservedLower.insert(ToLowerW(cand));
    return cand;
}

bool VerifyCopiedFileMatches(const std::wstring& src, const std::wstring& dst) {
    WIN32_FILE_ATTRIBUTE_DATA srcData{};
    WIN32_FILE_ATTRIBUTE_DATA dstData{};
    if (!GetFileAttributesExW(ToLongWinPath(src).c_str(), GetFileExInfoStandard, &srcData) ||
        !GetFileAttributesExW(ToLongWinPath(dst).c_str(), GetFileExInfoStandard, &dstData)) {
        return false;
    }
    if ((srcData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (dstData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        return false;
    }
    ULARGE_INTEGER srcSz{}, dstSz{};
    srcSz.LowPart = srcData.nFileSizeLow;
    srcSz.HighPart = srcData.nFileSizeHigh;
    dstSz.LowPart = dstData.nFileSizeLow;
    dstSz.HighPart = dstData.nFileSizeHigh;
    return srcSz.QuadPart == dstSz.QuadPart;
}

bool SameVolumePath(const std::wstring& a, const std::wstring& b) {
    WCHAR rootA[MAX_PATH]{}, rootB[MAX_PATH]{};
    if (GetVolumePathNameW(a.c_str(), rootA, ARRAYSIZE(rootA)) &&
        GetVolumePathNameW(b.c_str(), rootB, ARRAYSIZE(rootB))) {
        return _wcsicmp(rootA, rootB) == 0;
    }
    if (a.size() >= 2 && b.size() >= 2 && a[1] == L':' && b[1] == L':') {
        return towupper(a[0]) == towupper(b[0]);
    }
    return false;
}

unsigned ComputeWorkerCount(size_t jobCount) {
    unsigned hw = std::thread::hardware_concurrency();
    if (hw < 2) hw = 2;
    unsigned maxT = std::min<unsigned>(8u, hw);
    return static_cast<unsigned>(std::min<size_t>(maxT, std::max<size_t>(1, jobCount)));
}

void EnsureDirRecursive(const std::wstring& dir) {
    if (dir.empty()) return;
    std::wstring ldir = ToLongWinPath(dir);
    DWORD attr = GetFileAttributesW(ldir.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) return;
    std::wstring parent = ParentDirOf(dir);
    if (!parent.empty() && parent != dir) EnsureDirRecursive(parent);
    CreateDirectoryW(ldir.c_str(), nullptr);
}

bool IsValidFileName(const std::wstring& name) {
    if (name.empty() || name == L"." || name == L"..") return false;
    if (name.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos) return false;
    return true;
}

std::wstring ReplaceAllCase(const std::wstring& input, const std::wstring& findStr,
                            const std::wstring& replaceStr, bool caseSensitive) {
    if (findStr.empty()) return input;
    std::wstring hay = caseSensitive ? input : ToLowerW(input);
    std::wstring needle = caseSensitive ? findStr : ToLowerW(findStr);

    std::wstring out;
    out.reserve(input.size());
    size_t pos = 0;
    while (pos <= input.size()) {
        size_t found = hay.find(needle, pos);
        if (found == std::wstring::npos) {
            out.append(input, pos, std::wstring::npos);
            break;
        }
        out.append(input, pos, found - pos);
        out.append(replaceStr);
        pos = found + findStr.size();
    }
    return out;
}

bool CopySingleFileFast(const std::wstring& src, const std::wstring& dst, DWORD srcAttrs,
                        DWORD* outErr = nullptr, bool allowOverwrite = false) {
    if (outErr) *outErr = 0;
    std::wstring lsrc = ToLongWinPath(src);
    std::wstring ldst = ToLongWinPath(dst);
    DWORD dstAttrs = GetFileAttributesW(ldst.c_str());
    const bool overwriting = (dstAttrs != INVALID_FILE_ATTRIBUTES);

    if (overwriting && !allowOverwrite) {
        if (outErr) *outErr = ERROR_FILE_EXISTS;
        return false;
    }

    std::wstring writeTarget = dst;
    if (overwriting) {
        writeTarget = dst + L".macfinder.tmp." + std::to_wstring(GetCurrentThreadId());
        if (dstAttrs & FILE_ATTRIBUTE_READONLY) {
            SetFileAttributesW(ldst.c_str(), dstAttrs & ~FILE_ATTRIBUTE_READONLY);
        }
    }
    std::wstring lwrite = ToLongWinPath(writeTarget);

    COPYFILE2_EXTENDED_PARAMETERS params{};
    params.dwSize = sizeof(params);
    params.dwCopyFlags = allowOverwrite ? 0 : COPY_FILE_FAIL_IF_EXISTS;
    HRESULT hr = CopyFile2(lsrc.c_str(), lwrite.c_str(), &params);
    if (FAILED(hr)) {
        if (overwriting) DeleteFileW(lwrite.c_str());
        if (outErr) *outErr = HRESULT_CODE(hr);
        return false;
    }

    if (overwriting) {
        if (!MoveFileExW(lwrite.c_str(), ldst.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DWORD err = GetLastError();
            DeleteFileW(lwrite.c_str());
            if (outErr) *outErr = err;
            return false;
        }
    }

    if (srcAttrs != INVALID_FILE_ATTRIBUTES &&
        (srcAttrs & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM))) {
        SetFileAttributesW(ldst.c_str(), srcAttrs);
    }
    return true;
}

bool DeleteSingleFileFast(const std::wstring& path, DWORD attrs) {
    std::wstring lp = ToLongWinPath(path);
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY)) {
        SetFileAttributesW(lp.c_str(), attrs & ~FILE_ATTRIBUTE_READONLY);
    }
    return DeleteFileW(lp.c_str()) != FALSE;
}

bool RemoveEmptyTreeBottomUp(std::vector<std::wstring>& dirs) {
    bool allOk = true;
    // Reverse order deletes deepest subdirectories before parents.
    for (auto it = dirs.rbegin(); it != dirs.rend(); ++it) {
        std::wstring ld = ToLongWinPath(*it);
        DWORD attr = GetFileAttributesW(ld.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_READONLY)) {
            SetFileAttributesW(ld.c_str(), attr & ~FILE_ATTRIBUTE_READONLY);
        }
        if (!RemoveDirectoryW(ld.c_str())) {
            DWORD err = GetLastError();
            if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND) {
                allOk = false;
            }
        }
    }
    return allOk;
}

bool ExecuteTwoPhaseRenamePairs(const std::vector<std::pair<std::wstring, std::wstring>>& pairs,
                                std::vector<std::pair<std::wstring, std::wstring>>* outSucceeded) {
    if (outSucceeded) outSucceeded->clear();
    if (pairs.empty()) return true;

    struct PendingMove {
        std::wstring from;
        std::wstring to;
        std::wstring temp;
    };
    std::vector<PendingMove> moves;
    moves.reserve(pairs.size());

    ULONGLONG tick = GetTickCount64();
    for (size_t i = 0; i < pairs.size(); i++) {
        const auto& [from, to] = pairs[i];
        if (from.empty() || to.empty() || _wcsicmp(from.c_str(), to.c_str()) == 0) {
            if (from == to || from.empty() || to.empty()) continue;
        }
        std::wstring dir = ParentDirOf(from);
        std::wstring tmp = JoinPath(dir, L".__mf_ren_" + std::to_wstring(tick) + L"_" + std::to_wstring(i) + L".tmp");
        moves.push_back({from, to, tmp});
    }
    if (moves.empty()) return true;

    // Phase 1: move all sources to unique temp names (handles cycles and case-only renames!)
    std::vector<PendingMove> staged;
    staged.reserve(moves.size());
    bool phase1Ok = true;
    for (auto& m : moves) {
        if (MoveFileExW(ToLongWinPath(m.from).c_str(), ToLongWinPath(m.temp).c_str(), MOVEFILE_WRITE_THROUGH)) {
            staged.push_back(std::move(m));
        } else {
            phase1Ok = false;
        }
    }

    // Phase 2: move staged temps to final destination names
    bool phase2Ok = true;
    for (const auto& m : staged) {
        if (MoveFileExW(ToLongWinPath(m.temp).c_str(), ToLongWinPath(m.to).c_str(), MOVEFILE_WRITE_THROUGH)) {
            if (outSucceeded) outSucceeded->push_back({m.from, m.to});
        } else {
            // Attempt rollback to original name on failure
            MoveFileExW(ToLongWinPath(m.temp).c_str(), ToLongWinPath(m.from).c_str(), MOVEFILE_WRITE_THROUGH);
            phase2Ok = false;
        }
    }

    return phase1Ok && phase2Ok;
}

bool ShellDeleteFallback(HWND owner, const std::vector<std::wstring>& paths) {
    if (paths.empty()) return true;
    std::wstring from;
    for (const auto& p : paths) {
        from.append(p);
        from.push_back(L'\0');
    }
    from.push_back(L'\0');

    SHFILEOPSTRUCTW op{};
    op.hwnd = owner;
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    if (owner) {
        op.fFlags = 0;
    }
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}

bool ShellCopyMoveFallback(HWND owner, const std::vector<std::wstring>& paths,
                           const std::wstring& destDir, bool move) {
    if (paths.empty()) return true;
    return CopyFilesToFolder(owner, paths, destDir, move);
}

}  // namespace

// ---------------------------------------------------------------------------
// UndoManager
// ---------------------------------------------------------------------------

void UndoManager::Push(UndoRecord rec) {
    if (rec.pairs.empty()) return;
    m_redoStack.clear();
    m_undoStack.push_back(std::move(rec));
    if (m_undoStack.size() > kMaxRecords) {
        m_undoStack.erase(m_undoStack.begin());
    }
}

void UndoManager::Clear() {
    m_undoStack.clear();
    m_redoStack.clear();
}

bool UndoManager::Undo(HWND owner) {
    if (m_undoStack.empty()) return false;
    UndoRecord rec = std::move(m_undoStack.back());
    m_undoStack.pop_back();

    bool ok = false;
    switch (rec.kind) {
        case UndoActionKind::Rename:
        case UndoActionKind::BulkRename:
        case UndoActionKind::Move: {
            std::vector<std::pair<std::wstring, std::wstring>> rev;
            rev.reserve(rec.pairs.size());
            for (const auto& [from, to] : rec.pairs) rev.push_back({to, from});
            ok = ExecuteTwoPhaseRenamePairs(rev, nullptr);
            break;
        }
        case UndoActionKind::Copy:
        case UndoActionKind::CreateItem: {
            std::vector<std::wstring> created;
            for (const auto& [from, to] : rec.pairs) {
                if (!to.empty() && GetFileAttributesW(ToLongWinPath(to).c_str()) != INVALID_FILE_ATTRIBUTES) {
                    created.push_back(to);
                }
            }
            ok = created.empty() ? true : DeleteFiles(owner, created, false);
            break;
        }
    }

    if (ok) {
        m_redoStack.push_back(std::move(rec));
    }
    return ok;
}

bool UndoManager::Redo(HWND owner) {
    if (m_redoStack.empty()) return false;
    UndoRecord rec = std::move(m_redoStack.back());
    m_redoStack.pop_back();

    bool ok = false;
    switch (rec.kind) {
        case UndoActionKind::Rename:
        case UndoActionKind::BulkRename:
        case UndoActionKind::Move:
            ok = ExecuteTwoPhaseRenamePairs(rec.pairs, nullptr);
            break;
        case UndoActionKind::Copy: {
            ok = true;
            for (const auto& [from, to] : rec.pairs) {
                std::wstring destParent = ParentDirOf(to);
                if (!destParent.empty()) {
                    ok = FastCopyOrMove(owner, {from}, destParent, false) && ok;
                }
            }
            break;
        }
        case UndoActionKind::CreateItem: {
            // Re-creating arbitrary deleted pasted content isn't stored; keep clean no-op.
            ok = false;
            break;
        }
    }

    if (ok) {
        m_undoStack.push_back(std::move(rec));
    }
    return ok;
}

// ---------------------------------------------------------------------------
// FastCopyOrMove (Parallel CopyFile2 + instant same-volume MoveFileExW)
// ---------------------------------------------------------------------------

bool FastCopyOrMove(HWND owner,
                    const std::vector<std::wstring>& srcPaths,
                    const std::wstring& destDir,
                    bool move,
                    std::vector<std::pair<std::wstring, std::wstring>>* outOps) {
    if (outOps) outOps->clear();
    if (srcPaths.empty() || !IsRealDirectoryPath(destDir)) return false;

    const std::wstring normDest = StripTrailingSlash(destDir);
    std::vector<std::wstring> fallbackPaths;
    bool anySuccess = false;

    struct FileCopyJob {
        std::wstring src;
        std::wstring dst;
        DWORD srcAttrs = 0;
        size_t rootIdx = 0;
    };
    struct RootState {
        std::wstring src;
        std::wstring dst;
        bool isDir = false;
        std::vector<std::wstring> createdDirs;
        std::vector<std::wstring> srcDirs;
        std::vector<std::pair<std::wstring, std::wstring>> srcToDstFiles;
        std::atomic<bool> failed{false};
        bool needsFallback = false;
    };

    std::vector<std::unique_ptr<RootState>> roots;
    std::vector<FileCopyJob> jobs;
    std::unordered_set<std::wstring> reservedLower;

    for (const auto& rawSrc : srcPaths) {
        std::wstring src = StripTrailingSlash(rawSrc);
        DWORD srcAttr = GetFileAttributesW(ToLongWinPath(src).c_str());
        if (srcAttr == INVALID_FILE_ATTRIBUTES) continue;

        const bool isDir = (srcAttr & FILE_ATTRIBUTE_DIRECTORY) != 0;
        const bool isReparse = (srcAttr & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        std::wstring baseName = BaseNameOf(src);
        std::wstring dst = MakeUniqueDestPath(normDest, baseName, isDir, reservedLower);

        // Reparse points/junctions go cleanly through SHFileOperationW.
        if (isReparse) {
            fallbackPaths.push_back(src);
            continue;
        }

        // Instant O(1) rename when moving on the same volume.
        if (move && SameVolumePath(src, normDest)) {
            if (MoveFileExW(ToLongWinPath(src).c_str(), ToLongWinPath(dst).c_str(), MOVEFILE_WRITE_THROUGH)) {
                anySuccess = true;
                if (outOps) outOps->push_back({src, dst});
                continue;
            }
            DWORD err = GetLastError();
            if (err == ERROR_ACCESS_DENIED || err == ERROR_SHARING_VIOLATION) {
                fallbackPaths.push_back(src);
                continue;
            }
        }

        size_t rootIdx = roots.size();
        auto rs = std::make_unique<RootState>();
        rs->src = src;
        rs->dst = dst;
        rs->isDir = isDir;

        if (!isDir) {
            jobs.push_back({src, dst, srcAttr, rootIdx});
            roots.push_back(std::move(rs));
            continue;
        }

        // Prevent copying a directory into itself.
        std::wstring srcPfx = ToLowerW(src) + L"\\";
        std::wstring dstLow = ToLowerW(normDest);
        if (dstLow == ToLowerW(src) || dstLow.rfind(srcPfx, 0) == 0) {
            continue;
        }

        // Walk directory tree skipping reparse points.
        std::deque<std::pair<std::wstring, std::wstring>> queue;
        queue.push_back({src, dst});
        rs->srcDirs.push_back(src);
        rs->createdDirs.push_back(dst);

        while (!queue.empty()) {
            auto [curSrc, curDst] = std::move(queue.front());
            queue.pop_front();

            std::wstring pat = ToLongWinPath(JoinPath(curSrc, L"*"));
            WIN32_FIND_DATAW fd{};
            HANDLE hFind = FindFirstFileExW(pat.c_str(), FindExInfoBasic, &fd,
                                            FindExSearchNameMatch, nullptr,
                                            FIND_FIRST_EX_LARGE_FETCH);
            if (hFind == INVALID_HANDLE_VALUE) {
                rs->failed.store(true);
                rs->needsFallback = true;
                continue;
            }

            do {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                std::wstring childSrc = JoinPath(curSrc, fd.cFileName);
                std::wstring childDst = JoinPath(curDst, fd.cFileName);

                if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
                    rs->needsFallback = true;
                    continue;
                }
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    rs->srcDirs.push_back(childSrc);
                    rs->createdDirs.push_back(childDst);
                    queue.push_back({std::move(childSrc), std::move(childDst)});
                } else {
                    rs->srcToDstFiles.push_back({childSrc, childDst});
                    jobs.push_back({std::move(childSrc), std::move(childDst),
                                    fd.dwFileAttributes, rootIdx});
                }
            } while (FindNextFileW(hFind, &fd));
            FindClose(hFind);
        }

        if (rs->needsFallback) {
            fallbackPaths.push_back(src);
            // Drop jobs belonging to this root since Shell will handle it.
            jobs.erase(std::remove_if(jobs.begin(), jobs.end(),
                                      [rootIdx](const FileCopyJob& j) { return j.rootIdx == rootIdx; }),
                       jobs.end());
            roots.push_back(std::move(rs));
            continue;
        }

        // Create directory skeleton sequentially before parallel file copies.
        for (const auto& d : rs->createdDirs) {
            EnsureDirRecursive(d);
        }
        roots.push_back(std::move(rs));
    }

    // Run CopyFile2 across a bounded worker pool.
    if (!jobs.empty()) {
        std::atomic<size_t> nextJob{0};
        unsigned workers = ComputeWorkerCount(jobs.size());
        std::vector<std::thread> threads;
        threads.reserve(workers);

        auto workerFn = [&]() {
            while (true) {
                size_t idx = nextJob.fetch_add(1, std::memory_order_relaxed);
                if (idx >= jobs.size()) break;
                const auto& j = jobs[idx];
                DWORD err = 0;
                if (!CopySingleFileFast(j.src, j.dst, j.srcAttrs, &err)) {
                    roots[j.rootIdx]->failed.store(true, std::memory_order_relaxed);
                }
            }
        };

        if (workers == 1) {
            workerFn();
        } else {
            for (unsigned i = 0; i < workers; i++) threads.emplace_back(workerFn);
            for (auto& t : threads) t.join();
        }
    }

    // Finalize roots: record successes, clean up source on cross-volume move, queue failures.
    for (auto& rs : roots) {
        if (rs->needsFallback) continue;
        if (rs->failed.load(std::memory_order_relaxed)) {
            fallbackPaths.push_back(rs->src);
            continue;
        }
        if (move) {
            if (rs->isDir) {
                bool allVerified = true;
                for (const auto& [sf, df] : rs->srcToDstFiles) {
                    if (!VerifyCopiedFileMatches(sf, df)) {
                        allVerified = false;
                        break;
                    }
                }
                if (!allVerified) {
                    fallbackPaths.push_back(rs->src);
                    continue;
                }
                for (const auto& [sf, df] : rs->srcToDstFiles) {
                    if (VerifyCopiedFileMatches(sf, df)) {
                        DeleteSingleFileFast(sf, GetFileAttributesW(ToLongWinPath(sf).c_str()));
                    }
                }
                RemoveEmptyTreeBottomUp(rs->srcDirs);
            } else {
                if (!VerifyCopiedFileMatches(rs->src, rs->dst)) {
                    fallbackPaths.push_back(rs->src);
                    continue;
                }
                DeleteSingleFileFast(rs->src, GetFileAttributesW(ToLongWinPath(rs->src).c_str()));
            }
        }
        anySuccess = true;
        if (outOps) outOps->push_back({rs->src, rs->dst});
    }

    if (!fallbackPaths.empty()) {
        if (ShellCopyMoveFallback(owner, fallbackPaths, normDest, move)) {
            anySuccess = true;
        }
    }
    return anySuccess;
}

// ---------------------------------------------------------------------------
// FastPermanentDelete (Parallel DeleteFileW + junction-safe RemoveDirectoryW)
// ---------------------------------------------------------------------------

bool FastPermanentDelete(HWND owner, const std::vector<std::wstring>& paths) {
    if (paths.empty()) return false;

    if (owner) {
        const maci18n::UiLang lang = maci18n::GetUiLang();
        std::wstring msg = (paths.size() == 1)
            ? std::wstring(maci18n::Pick(
                lang,
                L"Permanently delete this item? This cannot be undone.\n\n",
                L"Supprimer d\u00e9finitivement cet \u00e9l\u00e9ment ? Cette action est irr\u00e9versible.\n\n",
                L"\u786e\u5b9a\u8981\u6c38\u4e45\u5220\u9664\u6b64\u9879\u5417\uff1f\u6b64\u64cd\u4f5c\u65e0\u6cd5\u64a4\u9500\u3002\n\n")) +
                BaseNameOf(paths[0])
            : std::wstring(maci18n::Pick(
                lang,
                L"Permanently delete the selected items? This cannot be undone.\n\n",
                L"Supprimer d\u00e9finitivement les \u00e9l\u00e9ments s\u00e9lectionn\u00e9s ? Cette action est irr\u00e9versible.\n\n",
                L"\u786e\u5b9a\u8981\u6c38\u4e45\u5220\u9664\u9009\u4e2d\u9879\u5417\uff1f\u6b64\u64cd\u4f5c\u65e0\u6cd5\u64a4\u9500\u3002\n\n")) +
                std::to_wstring(paths.size()) + L" " +
                maci18n::Pick(lang, L"items", L"\u00e9l\u00e9ments", L"\u4e2a\u9879\u76ee");
        int res = MessageBoxW(owner, msg.c_str(),
                              maci18n::Pick(lang, L"Delete Permanently", L"Suppression d\u00e9finitive", L"\u6c38\u4e45\u5220\u9664"),
                              MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        if (res != IDYES) return false;
    }

    struct FileDelJob {
        std::wstring path;
        DWORD attrs = 0;
    };
    std::vector<FileDelJob> files;
    std::vector<std::wstring> dirs;
    std::vector<std::wstring> failedItems;
    std::mutex failMu;

    for (const auto& raw : paths) {
        std::wstring p = StripTrailingSlash(raw);
        DWORD attr = GetFileAttributesW(p.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) continue;

        if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            files.push_back({std::move(p), attr});
            continue;
        }
        // CRITICAL: Never recurse into a directory reparse point (junction/symlink)!
        if (attr & FILE_ATTRIBUTE_REPARSE_POINT) {
            dirs.push_back(std::move(p));
            continue;
        }

        std::deque<std::wstring> queue;
        queue.push_back(p);
        dirs.push_back(p);
        while (!queue.empty()) {
            std::wstring cur = std::move(queue.front());
            queue.pop_front();
            std::wstring pat = JoinPath(cur, L"*");
            WIN32_FIND_DATAW fd{};
            HANDLE hFind = FindFirstFileExW(pat.c_str(), FindExInfoBasic, &fd,
                                            FindExSearchNameMatch, nullptr,
                                            FIND_FIRST_EX_LARGE_FETCH);
            if (hFind == INVALID_HANDLE_VALUE) {
                failedItems.push_back(cur);
                continue;
            }
            do {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                std::wstring child = JoinPath(cur, fd.cFileName);
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    dirs.push_back(child);
                    // Only traverse real directories, NEVER junctions/symlinks.
                    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                        queue.push_back(std::move(child));
                    }
                } else {
                    files.push_back({std::move(child), fd.dwFileAttributes});
                }
            } while (FindNextFileW(hFind, &fd));
            FindClose(hFind);
        }
    }

    if (!files.empty()) {
        std::atomic<size_t> nextIdx{0};
        unsigned workers = ComputeWorkerCount(files.size());
        auto workerFn = [&]() {
            while (true) {
                size_t i = nextIdx.fetch_add(1, std::memory_order_relaxed);
                if (i >= files.size()) break;
                if (!DeleteSingleFileFast(files[i].path, files[i].attrs)) {
                    DWORD err = GetLastError();
                    if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND) {
                        std::lock_guard<std::mutex> lock(failMu);
                        failedItems.push_back(files[i].path);
                    }
                }
            }
        };
        if (workers == 1) {
            workerFn();
        } else {
            std::vector<std::thread> threads;
            threads.reserve(workers);
            for (unsigned t = 0; t < workers; t++) threads.emplace_back(workerFn);
            for (auto& t : threads) t.join();
        }
    }

    RemoveEmptyTreeBottomUp(dirs);

    // Check if any root paths still exist (e.g. locked file or access denied).
    std::vector<std::wstring> remaining;
    for (const auto& p : paths) {
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) {
            remaining.push_back(p);
        }
    }
    if (!remaining.empty()) {
        return ShellDeleteFallback(owner, remaining);
    }
    return true;
}

// ---------------------------------------------------------------------------
// CalculateFolderSize (Parallel recursive walk, skips reparse points)
// ---------------------------------------------------------------------------

FolderSizeResult CalculateFolderSize(const std::wstring& dirPath,
                                     const std::atomic<uint64_t>* cancelGen,
                                     uint64_t expectedGen) {
    FolderSizeResult res;
    if (!IsRealDirectoryPath(dirPath)) return res;

    std::mutex qMu;
    std::condition_variable qCv;
    std::queue<std::wstring> queue;
    queue.push(StripTrailingSlash(dirPath));
    size_t activeWorkers = 0;
    bool done = false;

    std::atomic<uint64_t> totalBytes{0};
    std::atomic<uint64_t> fileCount{0};
    std::atomic<uint64_t> dirCount{0};
    std::atomic<bool> cancelled{false};

    unsigned hw = std::thread::hardware_concurrency();
    unsigned numWorkers = std::clamp<unsigned>(hw < 2 ? 2u : hw, 2u, 6u);

    auto workerFn = [&]() {
        while (true) {
            std::wstring cur;
            {
                std::unique_lock<std::mutex> lock(qMu);
                qCv.wait(lock, [&]() { return done || !queue.empty() || activeWorkers == 0; });
                if (done || (queue.empty() && activeWorkers == 0)) {
                    done = true;
                    qCv.notify_all();
                    return;
                }
                if (queue.empty()) continue;
                cur = std::move(queue.front());
                queue.pop();
                activeWorkers++;
            }

            if (cancelGen && cancelGen->load(std::memory_order_acquire) != expectedGen) {
                cancelled.store(true, std::memory_order_release);
                std::lock_guard<std::mutex> lock(qMu);
                done = true;
                activeWorkers--;
                qCv.notify_all();
                return;
            }

            uint64_t localBytes = 0;
            uint64_t localFiles = 0;
            uint64_t localDirs = 0;
            std::vector<std::wstring> subDirs;

            std::wstring pat = JoinPath(cur, L"*");
            WIN32_FIND_DATAW fd{};
            HANDLE hFind = FindFirstFileExW(pat.c_str(), FindExInfoBasic, &fd,
                                            FindExSearchNameMatch, nullptr,
                                            FIND_FIRST_EX_LARGE_FETCH);
            if (hFind != INVALID_HANDLE_VALUE) {
                do {
                    if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                        localDirs++;
                        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                            subDirs.push_back(JoinPath(cur, fd.cFileName));
                        }
                    } else {
                        localFiles++;
                        ULARGE_INTEGER sz{};
                        sz.LowPart = fd.nFileSizeLow;
                        sz.HighPart = fd.nFileSizeHigh;
                        localBytes += sz.QuadPart;
                    }
                } while (FindNextFileW(hFind, &fd));
                FindClose(hFind);
            }

            totalBytes.fetch_add(localBytes, std::memory_order_relaxed);
            fileCount.fetch_add(localFiles, std::memory_order_relaxed);
            dirCount.fetch_add(localDirs, std::memory_order_relaxed);

            {
                std::lock_guard<std::mutex> lock(qMu);
                for (auto& d : subDirs) queue.push(std::move(d));
                activeWorkers--;
                if (queue.empty() && activeWorkers == 0) done = true;
                qCv.notify_all();
            }
        }
    };

    std::vector<std::thread> threads;
    threads.reserve(numWorkers);
    for (unsigned i = 0; i < numWorkers; i++) threads.emplace_back(workerFn);
    for (auto& t : threads) t.join();

    res.totalBytes = totalBytes.load();
    res.fileCount = fileCount.load();
    res.dirCount = dirCount.load();
    res.cancelled = cancelled.load();
    return res;
}

// ---------------------------------------------------------------------------
// Bulk Rename Engine + Dark Modal Dialog
// ---------------------------------------------------------------------------

std::vector<std::wstring> ComputeBulkRenamePreview(const std::vector<FinderItem>& items,
                                                   const BulkRenameOptions& opts) {
    std::vector<std::wstring> out;
    out.reserve(items.size());

    const int pad = std::clamp(opts.padWidth, 1, 8);
    for (size_t i = 0; i < items.size(); i++) {
        const auto& it = items[i];
        std::wstring stem, ext;
        if (opts.keepExtension) {
            SplitStemExt(it.name, it.isDir, stem, ext);
        } else {
            stem = it.name;
        }

        if (!opts.findText.empty()) {
            stem = ReplaceAllCase(stem, opts.findText, opts.replaceText, opts.caseSensitive);
        }
        stem = opts.prefix + stem + opts.suffix;

        if (opts.addNumbering) {
            std::wstring num = std::to_wstring(opts.startNumber + static_cast<int>(i));
            if (static_cast<int>(num.size()) < pad) {
                num.insert(0, static_cast<size_t>(pad - static_cast<int>(num.size())), L'0');
            }
            if (!stem.empty()) stem.push_back(L'_');
            stem += num;
        }

        std::wstring candidate = stem + ext;
        if (candidate.empty()) candidate = it.name;
        out.push_back(std::move(candidate));
    }
    return out;
}

bool ExecuteBulkRename(HWND owner,
                       const std::vector<FinderItem>& items,
                       const std::vector<std::wstring>& newNames,
                       std::vector<std::pair<std::wstring, std::wstring>>& outExecutedPairs) {
    outExecutedPairs.clear();
    if (items.empty() || items.size() != newNames.size()) return false;

    std::vector<std::pair<std::wstring, std::wstring>> pairs;
    std::unordered_set<std::wstring> seenTargets;

    for (size_t i = 0; i < items.size(); i++) {
        const std::wstring& newName = newNames[i];
        if (!IsValidFileName(newName)) {
            if (owner) {
                MessageBoxW(owner,
                            maci18n::T(L"One or more target filenames contain invalid characters.",
                                       L"Un ou plusieurs noms contiennent des caract\u00e8res invalides.",
                                       L"\u4e00\u4e2a\u6216\u591a\u4e2a\u76ee\u6807\u6587\u4ef6\u540d\u5305\u542b\u65e0\u6548\u5b57\u7b26\u3002"),
                            maci18n::T(L"Bulk Rename", L"Renommage en lot", L"\u6279\u91cf\u91cd\u547d\u540d"),
                            MB_ICONERROR);
            }
            return false;
        }
        std::wstring parent = ParentDirOf(items[i].fullPath);
        std::wstring dst = JoinPath(parent, newName);
        if (!seenTargets.insert(ToLowerW(dst)).second) {
            if (owner) {
                MessageBoxW(owner,
                            maci18n::T(L"Two or more items would have the same name.",
                                       L"Deux \u00e9l\u00e9ments ou plus auraient le m\u00eame nom.",
                                       L"\u4e24\u4e2a\u6216\u591a\u4e2a\u9879\u76ee\u5c06\u4f7f\u7528\u76f8\u540c\u7684\u540d\u79f0\u3002"),
                            maci18n::T(L"Bulk Rename", L"Renommage en lot", L"\u6279\u91cf\u91cd\u547d\u540d"),
                            MB_ICONERROR);
            }
            return false;
        }
        if (items[i].name != newName) {
            pairs.push_back({items[i].fullPath, dst});
        }
    }

    if (pairs.empty()) return false;
    return ExecuteTwoPhaseRenamePairs(pairs, &outExecutedPairs) && !outExecutedPairs.empty();
}

namespace {

enum BulkCtrlId {
    kIdFind = 2001,
    kIdReplace,
    kIdPrefix,
    kIdSuffix,
    kIdNumCheck,
    kIdNumStart,
    kIdNumPad,
    kIdKeepExt,
    kIdPreviewList,
    kIdApply = IDOK,
    kIdCancel = IDCANCEL,
};

struct BulkDialogState {
    const std::vector<FinderItem>* items = nullptr;
    std::vector<std::wstring> previewNames;
    HWND editFind = nullptr;
    HWND editReplace = nullptr;
    HWND editPrefix = nullptr;
    HWND editSuffix = nullptr;
    HWND chkNum = nullptr;
    HWND editStart = nullptr;
    HWND editPad = nullptr;
    HWND chkKeepExt = nullptr;
    HWND list = nullptr;
    HFONT font = nullptr;
    HBRUSH bgBrush = nullptr;
    HBRUSH editBrush = nullptr;
    bool accepted = false;

    void RefreshPreview() {
        auto getText = [](HWND h) -> std::wstring {
            WCHAR buf[256]{};
            GetWindowTextW(h, buf, ARRAYSIZE(buf));
            return buf;
        };
        BulkRenameOptions opts;
        opts.findText = getText(editFind);
        opts.replaceText = getText(editReplace);
        opts.prefix = getText(editPrefix);
        opts.suffix = getText(editSuffix);
        opts.addNumbering = (SendMessageW(chkNum, BM_GETCHECK, 0, 0) == BST_CHECKED);
        opts.startNumber = std::max(0, _wtoi(getText(editStart).c_str()));
        opts.padWidth = std::clamp(_wtoi(getText(editPad).c_str()), 1, 8);
        opts.keepExtension = (SendMessageW(chkKeepExt, BM_GETCHECK, 0, 0) == BST_CHECKED);

        previewNames = ComputeBulkRenamePreview(*items, opts);
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(list);
        for (size_t i = 0; i < items->size(); i++) {
            LVITEMW lvi{};
            lvi.mask = LVIF_TEXT;
            lvi.iItem = static_cast<int>(i);
            lvi.pszText = const_cast<LPWSTR>((*items)[i].name.c_str());
            int row = ListView_InsertItem(list, &lvi);
            ListView_SetItemText(list, row, 1, const_cast<LPWSTR>(previewNames[i].c_str()));
        }
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list, nullptr, TRUE);
    }
};

LRESULT CALLBACK BulkRenameWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<BulkDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        st = reinterpret_cast<BulkDialogState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        return TRUE;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND: {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect(reinterpret_cast<HDC>(wParam), &rc, st->bgBrush);
            return 1;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, macui::kTextPrimaryRef);
            SetBkColor(hdc, macui::kCanvasColorRef);
            return reinterpret_cast<LRESULT>(st->bgBrush);
        }
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, macui::kTextPrimaryRef);
            SetBkColor(hdc, macui::kSurfaceColorRef);
            return reinterpret_cast<LRESULT>(st->editBrush);
        }
        case WM_COMMAND: {
            WORD id = LOWORD(wParam);
            WORD code = HIWORD(wParam);
            if (id == kIdApply && code == BN_CLICKED) {
                st->accepted = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == kIdCancel && code == BN_CLICKED) {
                st->accepted = false;
                DestroyWindow(hwnd);
                return 0;
            }
            if ((code == EN_CHANGE && (id == kIdFind || id == kIdReplace || id == kIdPrefix ||
                                       id == kIdSuffix || id == kIdNumStart || id == kIdNumPad)) ||
                (code == BN_CLICKED && (id == kIdNumCheck || id == kIdKeepExt))) {
                st->RefreshPreview();
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            st->accepted = false;
            DestroyWindow(hwnd);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

bool ShowBulkRenameDialog(HWND owner,
                          const std::vector<FinderItem>& items,
                          std::vector<std::pair<std::wstring, std::wstring>>& outExecutedPairs) {
    outExecutedPairs.clear();
    if (items.size() < 1) return false;

    static bool s_reg = false;
    constexpr PCWSTR kClass = L"MacFinder_BulkRenameDlg";
    if (!s_reg) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = BulkRenameWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        RegisterClassExW(&wc);
        s_reg = true;
    }

    const maci18n::UiLang lang = maci18n::GetUiLang();
    BulkDialogState st;
    st.items = &items;
    st.bgBrush = CreateSolidBrush(macui::kCanvasColorRef);
    st.editBrush = CreateSolidBrush(macui::kSurfaceColorRef);
    st.font = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, macui::kFontUi);

    RECT pr{};
    if (owner) GetWindowRect(owner, &pr);
    const int dlgW = 580;
    const int dlgH = 440;
    int px = owner ? (pr.left + ((pr.right - pr.left) - dlgW) / 2) : CW_USEDEFAULT;
    int py = owner ? (pr.top + ((pr.bottom - pr.top) - dlgH) / 2) : CW_USEDEFAULT;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, kClass,
        maci18n::Pick(lang, L"Bulk Rename", L"Renommage en lot", L"\u6279\u91cf\u91cd\u547d\u540d"),
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        px, py, dlgW, dlgH, owner, nullptr, GetModuleHandleW(nullptr), &st);
    if (!hwnd) {
        DeleteObject(st.font);
        DeleteObject(st.bgBrush);
        DeleteObject(st.editBrush);
        return false;
    }

    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));

    auto makeCtrl = [&](PCWSTR cls, PCWSTR txt, DWORD style, int x, int y, int w, int h, int id) {
        HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style,
                                 x, y, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                 GetModuleHandleW(nullptr), nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(st.font), FALSE);
        return c;
    };

    makeCtrl(L"STATIC", maci18n::Pick(lang, L"Find:", L"Rechercher :", L"\u67e5\u627e\uff1a"), 0, 16, 16, 86, 20, 0);
    st.editFind = makeCtrl(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP | WS_BORDER, 106, 14, 170, 24, kIdFind);

    makeCtrl(L"STATIC", maci18n::Pick(lang, L"Replace:", L"Remplacer :", L"\u66ff\u6362\u4e3a\uff1a"), 0, 294, 16, 86, 20, 0);
    st.editReplace = makeCtrl(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP | WS_BORDER, 382, 14, 170, 24, kIdReplace);

    makeCtrl(L"STATIC", maci18n::Pick(lang, L"Prefix:", L"Pr\u00e9fixe :", L"\u524d\u7f00\uff1a"), 0, 16, 48, 86, 20, 0);
    st.editPrefix = makeCtrl(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP | WS_BORDER, 106, 46, 170, 24, kIdPrefix);

    makeCtrl(L"STATIC", maci18n::Pick(lang, L"Suffix:", L"Suffixe :", L"\u540e\u7f00\uff1a"), 0, 294, 48, 86, 20, 0);
    st.editSuffix = makeCtrl(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP | WS_BORDER, 382, 46, 170, 24, kIdSuffix);

    st.chkNum = makeCtrl(L"BUTTON", maci18n::Pick(lang, L"Add numbering", L"Num\u00e9roter", L"\u6dfb\u52a0\u7f16\u53f7"),
                         BS_AUTOCHECKBOX | WS_TABSTOP, 16, 82, 128, 22, kIdNumCheck);
    makeCtrl(L"STATIC", maci18n::Pick(lang, L"Start:", L"D\u00e9but :", L"\u8d77\u59cb\uff1a"), 0, 152, 84, 46, 20, 0);
    st.editStart = makeCtrl(L"EDIT", L"1", ES_NUMBER | WS_TABSTOP | WS_BORDER, 200, 81, 48, 24, kIdNumStart);
    makeCtrl(L"STATIC", maci18n::Pick(lang, L"Digits:", L"Chiffres :", L"\u4f4d\u6570\uff1a"), 0, 260, 84, 52, 20, 0);
    st.editPad = makeCtrl(L"EDIT", L"2", ES_NUMBER | WS_TABSTOP | WS_BORDER, 314, 81, 42, 24, kIdNumPad);
    st.chkKeepExt = makeCtrl(L"BUTTON", maci18n::Pick(lang, L"Keep extension", L"Garder ext.", L"\u4fdd\u7559\u6269\u5c55\u540d"),
                             BS_AUTOCHECKBOX | WS_TABSTOP, 382, 82, 160, 22, kIdKeepExt);
    SendMessageW(st.chkKeepExt, BM_SETCHECK, BST_CHECKED, 0);

    st.list = CreateWindowExW(
        0, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_BORDER | LVS_REPORT | LVS_SINGLESEL | LVS_NOSORTHEADER,
        16, 118, 536, 242, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdPreviewList)),
        GetModuleHandleW(nullptr), nullptr);
    ListView_SetExtendedListViewStyle(st.list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    macui::StyleDarkListView(st.list);

    LVCOLUMNW c0{};
    c0.mask = LVCF_TEXT | LVCF_WIDTH;
    c0.cx = 260;
    c0.pszText = const_cast<LPWSTR>(maci18n::Pick(lang, L"Current Name", L"Nom actuel", L"\u5f53\u524d\u540d\u79f0"));
    ListView_InsertColumn(st.list, 0, &c0);
    LVCOLUMNW c1{};
    c1.mask = LVCF_TEXT | LVCF_WIDTH;
    c1.cx = 260;
    c1.pszText = const_cast<LPWSTR>(maci18n::Pick(lang, L"New Name", L"Nouveau nom", L"\u65b0\u540d\u79f0"));
    ListView_InsertColumn(st.list, 1, &c1);

    makeCtrl(L"BUTTON", maci18n::Pick(lang, L"Apply Rename", L"Appliquer", L"\u5e94\u7528\u91cd\u547d\u540d"),
             BS_DEFPUSHBUTTON | WS_TABSTOP, 336, 370, 108, 30, kIdApply);
    makeCtrl(L"BUTTON", maci18n::Pick(lang, L"Cancel", L"Annuler", L"\u53d6\u6d88"),
             BS_PUSHBUTTON | WS_TABSTOP, 452, 370, 100, 30, kIdCancel);

    st.RefreshPreview();
    SetFocus(st.editFind);

    if (owner) EnableWindow(owner, FALSE);
    MSG msg{};
    while (IsWindow(hwnd) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            st.accepted = false;
            DestroyWindow(hwnd);
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            GetFocus() != st.list) {
            st.accepted = true;
            DestroyWindow(hwnd);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (owner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }

    DeleteObject(st.font);
    DeleteObject(st.bgBrush);
    DeleteObject(st.editBrush);

    if (!st.accepted) return false;
    return ExecuteBulkRename(owner, items, st.previewNames, outExecutedPairs);
}

}  // namespace finder
