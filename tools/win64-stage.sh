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
# Both fonts are mandatory release assets, not downloads at application startup.
python3 "$root/tools/prepare-release-fonts.py" --dest "$stage/share/rustyrig/fonts" Inter Iosevka
cp -f "$root/bin/rrclient.exe" "$root/bin/rrclient-gtk.dll" "$stage/bin/"
# The client is not usable without its separately built audio worker.
cp -f "$prefix/bin/fwdsp.exe" "$prefix/bin/libfwdspmgr.dll" "$stage/bin/"
# The native host-audio plugin is a runtime module, not linked into rrclient.
wasapi="$prefix/lib/rustyrig/modules/audio/librustyaxe-wasapi.dll"
[[ -f "$wasapi" ]] || { echo "Missing native WASAPI backend: $wasapi" >&2; exit 1; }
cp -f "$wasapi" "$stage/bin/"
# RustyAxe's HTTP backend is deliberately not linked into the client.
# Ship it as a sibling module so standalone directory refreshes and
# RustyScript net.http.* continue working in the installed Win64 client.
http_curl="$prefix/lib/rustyrig/modules/http/librustyaxe-http-curl.dll"
[[ -s "$http_curl" ]] || {
  echo "Missing optional RustyAxe HTTP provider: $http_curl (build/install librustyaxe with WITH_HTTP_CURL=true)" >&2
  exit 1
}
cp -f "$http_curl" "$stage/bin/"
[[ -s "$stage/bin/librustyaxe-http-curl.dll" ]] || exit 1

# Network SDR bridge host and drivers are separate binaries.
# Never bundle USB RTL-SDR/rrsdr into the Windows client.
bridge_root="$root/../rustyrig-rrbridge/bin"
if [[ -f "$bridge_root/rrbridge.exe" ]]; then
  cp -f "$bridge_root/rrbridge.exe" "$stage/bin/"
  shopt -s nullglob
  for module in "$bridge_root"/rrbridge-*.dll; do
    cp -f "$module" "$stage/bin/"
  done
  shopt -u nullglob
  [[ -f "$stage/bin/rrbridge-kiwi.dll" ]] || {
    echo "Network rrbridge host built without the KiwiSDR module" >&2; exit 1;
  }
fi
# Native RX modem workers: keep external decoders in a private directory
# instead of placing 24 unavailable Linux-only names on the user's PATH.
modem_root="$root/../rustyrig-modems"
mkdir -p "$stage/bin/modems"
for modem in cw rtty hell mfsk navtex thor time wefax ft8 ft4; do
  binary="$modem_root/rrmodem-$modem.exe"
  [[ -s "$binary" ]] || { echo "Missing Win64 modem worker: $binary" >&2; exit 1; }
  cp -f "$binary" "$stage/bin/modems/"
done
echo "Bundled ten native UCRT64 modem decoders, including FT8/FT4"
# NovaSDR/UberSDR load Opus dynamically; PE import scanning cannot find it.
# Ship the native UCRT64 runtime explicitly for compressed SDR reception.
if [[ -f "$prefix/bin/libopus-0.dll" ]]; then
  cp -f "$prefix/bin/libopus-0.dll" "$stage/bin/"
fi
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
# Include the project-bundled GTK3 Windows themes. MSYS2 does not ship
# these, so copying only $prefix/share/themes leaves the theme toggle inert.
# GTK3 always looks for share/themes/NAME/gtk-3.0/gtk.css.
for name in Windows10 Windows10-Dark; do
  source_theme="$root/rrclient/win32/share/themes/$name"
  dest_theme="$stage/share/themes/$name"
  [[ -d "$source_theme" ]] || { echo "Missing bundled GTK theme: $source_theme" >&2; exit 1; }
  mkdir -p "$dest_theme"
  if [[ -d "$source_theme/gtk-3.0" ]]; then
    cp -a "$source_theme/gtk-3.0" "$dest_theme/"
  elif [[ -d "$source_theme/gtk-3.20" ]]; then
    # The light theme's upstream GTK 3.20 assets must be installed under
    # gtk-3.0; the 3.20 folder is an upstream source-layout convention.
    cp -a "$source_theme/gtk-3.20" "$dest_theme/gtk-3.0"
  fi
  [[ -s "$dest_theme/gtk-3.0/gtk.css" ]] || {
    echo "Theme $name lacks gtk-3.0/gtk.css; refusing broken installer" >&2
    exit 1
  }
  echo "Bundled GTK3 theme $name ($dest_theme/gtk-3.0/gtk.css)"
done
# GTK can fall back to its built-in Adwaita variant on GTK3 builds
# without an external Adwaita folder.
# The MSYS2 UCRT64 libcurl uses an MSYS2 installation-time CA path,
# which is absent on end-user Windows hosts. Ship the distro-maintained
# Mozilla-trust bundle and fail the build if it cannot be located.
ca_bundle=""
for candidate in \
  "$prefix/etc/ssl/certs/ca-bundle.crt" \
  "$prefix/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem" \
  "$prefix/etc/pki/ca-trust/extracted/openssl/ca-bundle.trust.crt"; do
  if [[ -s "$candidate" ]] && grep -q -- 'BEGIN CERTIFICATE' "$candidate"; then
    ca_bundle=$candidate
    break
  fi
done
[[ -n "$ca_bundle" ]] || {
  echo "Missing native UCRT64 certificate trust bundle. Install mingw-w64-ucrt-x86_64-ca-certificates and run update-ca-trust." >&2
  exit 1
}
mkdir -p "$stage/share/ca-certificates"
cp -f -- "$ca_bundle" "$stage/share/ca-certificates/ca-bundle.crt"
test -s "$stage/share/ca-certificates/ca-bundle.crt" || exit 1
echo "Bundled CA certificate roots from $ca_bundle"
# GStreamer may run its plugin scanner as an auxiliary Win64 process.
# Bundle it alongside the plugins instead of depending on MSYS2 at runtime.
if [[ -d "$prefix/libexec/gstreamer-1.0" ]]; then
  mkdir -p "$stage/libexec/gstreamer-1.0"
  cp -a "$prefix/libexec/gstreamer-1.0/." "$stage/libexec/gstreamer-1.0/"
fi
# SQLite must initialize new user databases from a read-only installed
# template. The database itself lives in the user's GLib state directory.
schema="$root/sql/sqlite.client.sql"
[[ -s "$schema" ]] || { echo "Missing client SQLite schema: $schema" >&2; exit 1; }
mkdir -p "$stage/share/rustyrig/sql"
cp -f "$schema" "$stage/share/rustyrig/sql/sqlite.client.sql"
[[ -s "$stage/share/rustyrig/sql/sqlite.client.sql" ]] || {
  echo "Client SQL template was not staged" >&2; exit 1;
}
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
# No normal .cmd launcher: the installed executable is a native Windows GUI
# program and initializes its own runtime paths / persistent diagnostic log.
# The optional debug entrypoint explicitly attaches to the caller's console.
printf '%s\r\n' \
  '@echo off' \
  'cd /d "%~dp0"' \
  'set "RUSTYRIG_DEBUG_CONSOLE=1"' \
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
