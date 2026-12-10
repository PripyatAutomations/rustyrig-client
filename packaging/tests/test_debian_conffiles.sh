#!/usr/bin/env bash
set -euo pipefail
export PATH="$PATH:/usr/sbin:/sbin"
export LC_ALL=C
cd "$(dirname "$0")/../.."
for tool in dh_installdeb fakeroot dpkg dpkg-deb; do
   if ! command -v "$tool" >/dev/null 2>&1; then
      echo "SKIP: Debian conffile tests require $tool"
      exit 0
   fi
done
work=$(mktemp -d)
cleanup() {
   local status=$?
   if (( status != 0 )); then
      for log in "$work/"*.log; do
         [[ ! -f $log ]] || tail -20 "$log" >&2
      done
   fi
   rm -rf "$work"
}
trap cleanup EXIT

# Stage the package's actual configuration install loop in isolation.
mkdir -p "$work/source/debian" "$work/source/config"
cp -a config/. "$work/source/config/"
cp debian/control debian/changelog "$work/source/debian/"

awk '
   /^\tfor cfg in config\/rrclient.*; do \\$/ && !found {
      print "all:"
      found=1
      printing=1
   }
   printing { print; if ($0 !~ /\\$/) exit }
' debian/rules > "$work/source/Makefile"
test -s "$work/source/Makefile"
(
   cd "$work/source"
   make -s RR_BUILD_SERVER=yes CONF_DIR=/etc/rustyrig
   
   fakeroot dh_installdeb -prustyrig-client > "$work/installdeb.log" 2>&1
)
test -f "$work/source/debian/rustyrig-client/etc/rustyrig/rrclient.cfg"
for config in "$work/source/debian/rustyrig-client/etc/rustyrig/"*; do
   grep -Fxq "/etc/rustyrig/$(basename "$config")" "$work/source/debian/rustyrig-client/DEBIAN/conffiles"
done
for foreign in callsign-lookup.cfg callsign-lookup.srv.cfg rrclient.callsign-lookup.cfg rrserver.callsign-lookup.cfg; do
   test ! -e "$work/source/debian/rustyrig-client/etc/rustyrig/$foreign"
done


# No maintainer scripts run here: dpkg only touches temporary install roots.
# Use dh_installdeb's actual conffile metadata in the fixture package.
mkdir -p "$work/package/etc/rustyrig" "$work/package/DEBIAN"
cp "$work/source/debian/rustyrig-client/DEBIAN/conffiles" "$work/conffiles"
cp "$work/source/debian/rustyrig-client/etc/rustyrig/"* "$work/package/etc/rustyrig/"
printf 'packaged-default-v1\n' > "$work/package/etc/rustyrig/rrclient.cfg"
build_package() {
   local version=$1
   cat > "$work/package/DEBIAN/control" <<EOF
Package: rustyrig-client
Version: $version
Architecture: all
Maintainer: Test <test@example.invalid>
Description: Isolated conffile upgrade test
EOF
   dpkg-deb --build --root-owner-group "$work/package" "$work/fixture-$version.deb" >/dev/null
}
install_package() {
   local root=$1 version=$2
   mkdir -p "$root"
   dpkg --force-not-root --root="$root" --log="$root/dpkg.log" --install "$work/fixture-$version.deb"
}
build_package 1 # Reproduce the old package, which did not declare conffiles.
cp "$work/conffiles" "$work/package/DEBIAN/conffiles"
build_package 2
printf 'packaged-default-v3\n' > "$work/package/etc/rustyrig/rrclient.cfg"
build_package 3

for scenario in migration upgrade; do
   root="$work/$scenario"
   if [[ $scenario == migration ]]; then old=1; new=2; else old=2; new=3; fi
   install_package "$root" "$old" > "$work/$scenario-install.log" 2>&1
   printf 'my-local-settings\n' > "$root/etc/rustyrig/rrclient.cfg"
   # A blank response accepts dpkg's default, which must keep the local file.
   printf '\n' | install_package "$root" "$new" > "$work/$scenario-upgrade.log" 2>&1
   grep -Fq '[default=N]' "$work/$scenario-upgrade.log"
   grep -Fxq 'my-local-settings' "$root/etc/rustyrig/rrclient.cfg"
   test -f "$root/etc/rustyrig/rrclient.cfg.dpkg-dist"
done
grep -Fxq 'packaged-default-v1' "$work/migration/etc/rustyrig/rrclient.cfg.dpkg-dist"
grep -Fxq 'packaged-default-v3' "$work/upgrade/etc/rustyrig/rrclient.cfg.dpkg-dist"
echo 'PASS: Debian configs are conffiles; normal and legacy upgrades prompt and default to keeping local edits'
