"""Generate the per-user NSIS installer and an explicit uninstall inventory."""

import re
import sys
from pathlib import Path


def quote(path):
    return str(path).replace("/", "\\").replace("$", "$$")


def generate(stage: Path, version: str, output: Path) -> str:
    if not re.fullmatch(r"\d+\.\d+\.\d+", version):
        raise ValueError("Expected a numeric release version")
    if not (stage / "bin/snow_shot.exe").is_file():
        raise ValueError("Missing Snow Shot executable")
    files, directories = [], []
    for path in sorted(stage.rglob("*")):
        if path.is_symlink():
            raise ValueError(f"Unexpected symlink in install tree: {path}")
        name = quote(path.relative_to(stage))
        if path.is_dir():
            directories.append(f'  RMDir "$INSTDIR\\{name}"')
        else:
            files.append(f'  Delete "$INSTDIR\\{name}"')
    cleanup = "\n".join(files + directories[::-1])
    icon = Path(__file__).resolve().parents[1] / "snow_shot/resources/app-icon.ico"
    return rf'''Unicode true
RequestExecutionLevel user
Name "Snow Shot Personal"
OutFile "{quote(output)}"
InstallDir "$LOCALAPPDATA\Programs\SnowShotPersonal"
Icon "{quote(icon)}"
UninstallIcon "{quote(icon)}"
SetCompressor /SOLID lzma
VIProductVersion "{version}.0"
VIAddVersionKey /LANG=1033 "ProductName" "Snow Shot Personal"
VIAddVersionKey /LANG=1033 "ProductVersion" "{version}"
VIAddVersionKey /LANG=1033 "FileVersion" "{version}.0"
VIAddVersionKey /LANG=1033 "FileDescription" "Snow Shot Personal installer"
VIAddVersionKey /LANG=1033 "LegalCopyright" "Copyright (C) 2025-2026 mg-chao"
!define REGKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\SnowShotPersonal"
Page instfiles
UninstPage uninstConfirm
UninstPage instfiles
Section
  SetShellVarContext current
  SetOutPath "$INSTDIR"
  File /r "{quote(stage)}\*"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  WriteRegStr HKCU "${{REGKEY}}" "DisplayName" "Snow Shot Personal"
  WriteRegStr HKCU "${{REGKEY}}" "DisplayVersion" "{version}"
  WriteRegStr HKCU "${{REGKEY}}" "DisplayIcon" "$INSTDIR\bin\snow_shot.exe"
  WriteRegStr HKCU "${{REGKEY}}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${{REGKEY}}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  SetOutPath "$INSTDIR\bin"
  CreateShortcut "$SMPROGRAMS\Snow Shot Personal.lnk" "$INSTDIR\bin\snow_shot.exe"
  CreateShortcut "$DESKTOP\Snow Shot Personal.lnk" "$INSTDIR\bin\snow_shot.exe"
SectionEnd

Section "Uninstall"
  SetShellVarContext current
  Delete "$SMPROGRAMS\Snow Shot Personal.lnk"
  Delete "$DESKTOP\Snow Shot Personal.lnk"
  DeleteRegKey HKCU "${{REGKEY}}"
{cleanup}
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
SectionEnd
'''


if __name__ == "__main__":
    root, release, installer, source = sys.argv[1:]
    Path(source).write_text(generate(Path(root).resolve(), release, Path(installer).resolve()),
                            encoding="utf-8-sig")
