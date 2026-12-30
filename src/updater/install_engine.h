#pragma once

#include <windows.h>

#include <string>

namespace macinstall {

enum class InstallMode : int {
    None = 0,
    Shell = 1,
    App = 2,
};

std::wstring GetProgramFilesInstallDir();
std::wstring GetExeDirectory();
bool IsInstalledInProgramFiles();
InstallMode DetectCurrentInstallMode();
bool IsWindowsTransparencyDisabled();
bool EnableWindowsTransparencyNow();
bool HasLocalPackageBinaries(const std::wstring& dir);
bool FindInstallScript(const std::wstring& baseDir, std::wstring& outScript);
bool FindUninstallScript(const std::wstring& baseDir, std::wstring& outScript);

bool SwitchInstallMode(InstallMode mode, std::wstring& outErr);
bool LaunchInstalledMode(const std::wstring& installDir, InstallMode mode, std::wstring& outErr);

bool RunInstallFromPackage(const std::wstring& pkgDir,
                           InstallMode mode,
                           bool registerFinder,
                           bool enableTransparency,
                           std::wstring& outErr);

bool RunUninstall(const std::wstring& baseDir, std::wstring& outErr);

}  // namespace macinstall
