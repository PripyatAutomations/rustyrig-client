#!/usr/bin/env bash
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$ROOT"
source rrclient/tests/irc-adapter.sh
${CC:-cc} -I. -Iinc -Ibuild/${PROFILE:-radio} \
   -c rrclient/tests/userlist_sessions.c ${LDFLAGS:-} -o "$work/userlist_sessions.o"
${CC:-cc} "$work/userlist_sessions.o" -L. -Wl,-rpath,"$PWD" \
   -lrrprotocol -lrustyirc -lrustyaxe ${LDFLAGS:-} -lrustyui-curses -o "$work/userlist_sessions"
"$work/userlist_sessions"
