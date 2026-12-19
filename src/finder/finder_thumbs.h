#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

namespace finder {

// Returns true for camera RAW image extensions (TIFF-based and proprietary).
bool IsRawImageExt(const std::wstring& nameOrPath);

// Fast-path extractor for embedded JPEG previews inside JPEGs (EXIF IFD1 / MPF)
// and TIFF-based RAW files (.cr2, .nef, .arw, .dng, .orf, .rw2, .pef).
// Applies EXIF orientation (1..8) and scales to targetPx.
// Returns nullptr if no usable embedded preview is found so caller can fall back.
HBITMAP DecodeEmbeddedPreviewHBitmap(const std::wstring& fullPath, int targetPx);

// Loads a composed tilePx x tilePx thumbnail HBITMAP from the persistent on-disk
// cache (%LOCALAPPDATA%\MacIslandDock\thumbcache), or builds it via
// DecodeEmbeddedPreviewHBitmap -> LoadShellThumbnailHBitmap -> ComposeThumbnailTile
// and writes it atomically to disk.
HBITMAP LoadOrBuildThumbTile(const std::wstring& fullPath,
                             uint64_t sizeBytes,
                             const FILETIME& mtime,
                             int tilePx,
                             bool* outCacheHit = nullptr);

// Reads just the cache entry (no decoding) — useful for diagnostics and tests.
HBITMAP ReadThumbCacheTile(const std::wstring& fullPath,
                           uint64_t sizeBytes,
                           const FILETIME& mtime,
                           int tilePx);

// Computes the full cache file path for a given item/size/mtime/tilePx key.
std::wstring GetThumbCachePath(const std::wstring& fullPath,
                               uint64_t sizeBytes,
                               const FILETIME& mtime,
                               int tilePx);

// Trims the thumbnail cache directory to targetBytes when total size exceeds maxBytes,
// deleting oldest files by ftLastWriteTime first.
void PruneThumbCacheIfNeeded(uint64_t maxBytes = 256ull * 1024 * 1024,
                             uint64_t targetBytes = 192ull * 1024 * 1024);

// Schedules an asynchronous background prune if the write threshold is reached.
void MaybeScheduleThumbCachePrune();

// Overrides the cache root directory (primarily for isolated unit tests).
// Pass empty string to revert to %LOCALAPPDATA%\MacIslandDock\thumbcache.
void SetThumbCacheRootOverride(const std::wstring& dir);

}  // namespace finder
