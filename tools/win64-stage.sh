#!/usr/bin/env bash
# Experimental MSYS2 UCRT64 staging helper. Invoke with bash; no POSIX host
# or Linux installation paths are changed. Packaging is not a build test.
set -euo pipefail
if [[ "${MSYSTEM:-}" != UCRT64 ]]; then
  echo "Run in an MSYS2 UCRT64 shell (MSYSTEM=UCRT64)." >&2
  exit 1
fi
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
prefix=${MINGW_PREFIX:-/ucrt64}
stage=${1:-"$root/build/win64-stage"}
[[ "$stage" = /* ]] || stage="$PWD/$stage"
for tool in objdump awk cp find; do
  command -v "$tool" >/dev/null || { echo "Missing $tool" >&2; exit 1; }
done
[[ -f "$root/bin/rrclient.exe" ]] || { echo "Missing bin/rrclient.exe: build the Windows target first." >&2; exit 1; }
[[ -f "$root/bin/rrclient-gtk.dll" ]] || { echo "Missing bin/rrclient-gtk.dll: GTK frontend DLL has not been linked." >&2; exit 1; }
[[ -d "$prefix/bin" ]] || { echo "Missing MSYS2 runtime $prefix/bin" >&2; exit 1; }
[[ -f "$prefix/bin/fwdsp.exe" ]] || {
  echo "Missing native fwdsp.exe: audio codecs and PCM processing require the GStreamer child." >&2
  exit 1
}
[[ -f "$prefix/bin/libfwdspmgr.dll" ]] || {
  echo "Missing native libfwdspmgr.dll: the client cannot manage audio workers." >&2
  exit 1
}
[[ "$stage" != "$root" && "$stage" != / && "$stage" != "$prefix" ]] || {
  echo "Refusing to stage over source root, /, or the toolchain." >&2
  exit 1
}
# Rebuild cleanly so an upgraded MSYS2 runtime cannot leave stale DLLs in
# the installer. Do not erase an arbitrary populated destination.
if [[ -d "$stage" ]]; then
  if [[ -f "$stage/.rustyrig-win64-stage" ]]; then
    rm -rf -- "$stage/bin" "$stage/lib" "$stage/libexec" "$stage/share" "$stage/config"
    rm -f -- "$stage/RustyRig.cmd" "$stage/RustyRig-Debug.cmd" "$stage/manifest.txt"
  elif [[ -n "$(find "$stage" -mindepth 1 -print -quit)" ]]; then
    echo "Nonempty directory is not a RustyRig stage: $stage" >&2
    exit 1
  fi
fi
mkdir -p "$stage/bin" "$stage/lib" "$stage/libexec" "$stage/share" "$stage/config"
touch "$stage/.rustyrig-win64-stage"
cp -f "$root/bin/rrclient.exe" "$root/bin/rrclient-gtk.dll" "$stage/bin/"
# The client is not usable without its separately built audio worker.
cp -f "$prefix/bin/fwdsp.exe" "$prefix/bin/libfwdspmgr.dll" "$stage/bin/"
# Copy locally built RustyRig DLLs (including librrprotocol and librustyaxe).
shopt -s nullglob
project_dlls=("$root"/*.dll "$root/bin"/*.dll)
for dll in "${project_dlls[@]}"; do cp -f "$dll" "$stage/bin/"; done
# GTK/GStreamer need plugin modules and share data, not only the linked DLLs.
for dir in gstreamer-1.0 gio/modules gdk-pixbuf-2.0 gtk-3.0; do
  if [[ -d "$prefix/lib/$dir" ]]; then
    mkdir -p "$stage/lib/$dir"
    cp -a "$prefix/lib/$dir/." "$stage/lib/$dir/"
  fi
done
for dir in glib-2.0/schemas icons/hicolor icons/Adwaita themes; do
  if [[ -d "$prefix/share/$dir" ]]; then
    mkdir -p "$stage/share/$dir"
    cp -a "$prefix/share/$dir/." "$stage/share/$dir/"
  fi
done
# GStreamer may run its plugin scanner as an auxiliary Win64 process.
# Bundle it alongside the plugins instead of depending on MSYS2 at runtime.
if [[ -d "$prefix/libexec/gstreamer-1.0" ]]; then
  mkdir -p "$stage/libexec/gstreamer-1.0"
  cp -a "$prefix/libexec/gstreamer-1.0/." "$stage/libexec/gstreamer-1.0/"
fi
# Avoid the Linux paths in the sample config. No installed config is replaced.
sed -e 's@^path.modules=.*@path.modules=./bin@' \
    -e 's@^path.help-dir=.*@path.help-dir=./share/rustyrig/help@' \
    -e '/^\[fwdsp\]$/a path=./bin/fwdsp.exe' \
    -e 's@^recording.path=\$HOME/rrclient-recordings/.*@recording.path=%LOCALAPPDATA%/RustyRig/recordings@' \
    -e 's@^log.file=/var/log/fwdsp-cli.log$@log.file=@' \
    -e 's@pulsesrc name=processor-mic client-name=rrclient-mic do-timestamp=true@autoaudiosrc name=processor-mic@g' \
    -e 's@pulsesink device=default name=processor-speaker client-name=rrclient-speaker@autoaudiosink name=processor-speaker@g' \
    -e 's@rrclient-gtk\.so@rrclient-gtk.dll@g' \
    "$root/config/rrclient.cfg" > "$stage/config/rrclient.cfg.example"
if grep -Eq 'pulsesrc|pulsesink|/var/log|/usr/libexec/rustyrig/fwdsp' "$stage/config/rrclient.cfg.example"; then
  echo "Linux-only fwdsp defaults leaked into the Windows client config." >&2
  exit 1
fi
# The config uses a relative module directory. Launch from the installation
# root, regardless of the Start Menu / Explorer working directory.
# The ordinary launcher redirects high-volume diagnostics to a file. Writing
# every log character to a QEMU/Windows console is surprisingly expensive and
# can stall the application in synchronous stdout/stderr writes.
# A separate debug launcher keeps console output available on demand.
printf '%s\r\n' \
  '@echo off' \
  'cd /d "%~dp0"' \
  'set "PATH=%~dp0bin;%PATH%"' \
  'set "GST_PLUGIN_SYSTEM_PATH_1_0=%~dp0lib\\gstreamer-1.0"' \
  'set "GST_PLUGIN_SCANNER=%~dp0libexec\\gstreamer-1.0\\gst-plugin-scanner.exe"' \
  'set "GSETTINGS_SCHEMA_DIR=%~dp0share\\glib-2.0\\schemas"' \
  'if not exist "%LOCALAPPDATA%\\RustyRig\\logs" mkdir "%LOCALAPPDATA%\\RustyRig\\logs"' \
  'echo RustyRig session %DATE% %TIME%>>"%LOCALAPPDATA%\\RustyRig\\logs\\client-console.log"' \
  '"%~dp0bin\\rrclient.exe" %* >>"%LOCALAPPDATA%\\RustyRig\\logs\\client-console.log" 2>&1' \
  > "$stage/RustyRig.cmd"
printf '%s\r\n' \
  '@echo off' \
  'cd /d "%~dp0"' \
  'set "PATH=%~dp0bin;%PATH%"' \
  'set "GST_PLUGIN_SYSTEM_PATH_1_0=%~dp0lib\\gstreamer-1.0"' \
  'set "GST_PLUGIN_SCANNER=%~dp0libexec\\gstreamer-1.0\\gst-plugin-scanner.exe"' \
  'set "GSETTINGS_SCHEMA_DIR=%~dp0share\\glib-2.0\\schemas"' \
  '"%~dp0bin\\rrclient.exe" %*' \
  > "$stage/RustyRig-Debug.cmd"
# Resolve MinGW import dependencies for the executable, local DLLs and plugins.
# Fail loudly on unknown missing imports instead of silently shipping a broken
# archive. Windows system libraries are supplied by the OS.
declare -A seen=()
queue=()
while IFS= read -r -d '' file; do queue+=("$file"); done < <(find "$stage/bin" "$stage/lib" "$stage/libexec" -type f \( -iname '*.dll' -o -iname '*.exe' \) -print0)
for (( i=0; i<${#queue[@]}; i++ )); do
  binary=${queue[i]}
  while IFS= read -r dep; do
    [[ -n "$dep" ]] || continue
    key=${dep,,}
    [[ "${seen[$key]:-}" ]] && continue
    seen[$key]=1
    [[ -f "$stage/bin/$dep" ]] && continue
    # Case-insensitive resolution for MinGW imports.
    found=$(find "$prefix/bin" -maxdepth 1 -type f -iname "$dep" -print -quit)
    if [[ -n "$found" ]]; then
      cp -f "$found" "$stage/bin/"
      queue+=("$stage/bin/${found##*/}")
      continue
    fi
    # The packaging host is Windows. Its native OS DLLs must never be
    # copied into the app bundle. Check the actual system directory rather
    # than maintaining an ever-growing, incomplete name allowlist.
    # cygpath maps the Windows directory to an MSYS2 pathname; the target
    # filesystem is case-insensitive, matching PE import lookup semantics.
    if command -v cygpath >/dev/null 2>&1; then
      win_system_dir=$(cygpath -u "${WINDIR:-C:\\Windows}")/System32
      if [[ -f "$win_system_dir/$dep" ]]; then
        continue
      fi
    fi
    case "$key" in
      api-ms-win-*|ext-ms-*|kernel32.dll|user32.dll|gdi32.dll|gdiplus.dll|advapi32.dll|shell32.dll|ole32.dll|oleaut32.dll|ws2_32.dll|ntdll.dll|msvcrt.dll|ucrtbase.dll|comdlg32.dll|comctl32.dll|rpcrt4.dll|crypt32.dll|bcrypt.dll|bcryptprimitives.dll|secur32.dll|shlwapi.dll|version.dll|winmm.dll|imm32.dll|dwmapi.dll|setupapi.dll|iphlpapi.dll|dnsapi.dll|dbghelp.dll|psapi.dll|winspool.drv|msimg32.dll|netapi32.dll|userenv.dll|wtsapi32.dll|hid.dll|cfgmgr32.dll|normaliz.dll|usp10.dll|opengl32.dll|glu32.dll|d3d11.dll|dxgi.dll|dxguid.dll|dwrite.dll|d2d1.dll|propsys.dll|winhttp.dll|wininet.dll|wldap32.dll|wsock32.dll|imagehlp.dll|powrprof.dll|mpr.dll|avrt.dll|mfplat.dll|mf.dll|mfreadwrite.dll|mfuuid.dll|strmiids.dll|quartz.dll) ;;
      *) echo "Unresolved DLL import: $dep (required by $binary)" >&2; exit 1 ;;
    esac
  done < <(objdump -p "$binary" 2>/dev/null | awk '/DLL Name:/{print $3}')
done
if [[ -f "$stage/bin/msys-2.0.dll" ]]; then
  echo "Refusing an MSYS POSIX-runtime build (msys-2.0.dll found)." >&2
  exit 1
fi
(cd "$stage" && find . -type f -print | LC_ALL=C sort > manifest.txt)
echo "Staged Win64 distribution: $stage"
echo "Experimental packaging only: Windows build and runtime remain unverified."
