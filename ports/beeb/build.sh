#!/usr/bin/env bash
# The BBC Micro personality: the beeb program (src/ here), built with ossys-cc, and its manifest. Installed as
#
#   /usr/systems/bbc/bin/beeb            the program, for the group bbc (component.json's image-groups): staged in
#                                        .cache/ports/systems/bbc, never in out/, which goes into the image whole
#   /usr/systems/bbc/configure/          Configure ▸ BBC Micro, the section the manifest names, and its picture: the group's
#   /apps/Utilities/!BBCMicro            the application, the group's too, staged in .cache/ports/systems/bbc-apps
#   /usr/lib/personalities/bbc.json      the manifest (personality.json beside this file), in out/ for everyone, as every
#                                        group's personality's is: someone outside the group is told whose it is
#
# The manifest is all the base needs to know of it: the Personalities module reads every one in that directory, so the
# files it recognises are started by the program it names, and Configure ▸ System lists it, for the group's members.
#
# beeb is a plain POSIX program: no threads, no setjmp, no Asyncify (it never forks). It turns hot 6502 code into
# WebAssembly while it runs (src/jit.c, ADR 0086's facility): -ossys-jit, a table that can grow. The screen's window is OSSys's (the
# base's packages/c: the C bindings and the desktop program's layer). It is marked as the personality bbc's
# program (a custom section "ossys.confine" naming it, appended here), so the kernel holds it to the manifest's reach
# where the user has chosen to confine the personality (ADR 0138; unconfined, the default, it is a program like any other).
#
# No ROM is built, fetched or installed here: the user's own are looked for at run time (src/roms.c). The component's own
# test ROM (roms/testrom.s, assembled by tools/asm6502.ts) is built into .cache/bbc for the tests, never into the image.
# With --native, also a build for the build machine itself into .cache/bbc/native/beeb (the tests run it).
source "${OSSYS_ROOT:?the base checkout: pnpm ports sets it}/toolchains/ports/lib.sh"
here="$(port beeb)"
work="$repo/.cache/bbc"
mkdir -p "$work/bin"
srcs=("$here"/src/*.c)
c="$repo/packages/c"
app="$here/../../apps/Utilities/!BBCMicro" stage="$ports/systems/bbc" apps="$ports/systems/bbc-apps/Utilities"

# Where these were before 1.5.2, for everyone: out/ is packed whole, so what an older build left there goes.
rm -rf "$out/usr/bin/beeb" "$out/usr/lib/personalities/bbc"

if ! up_to_date beeb "${srcs[@]}" "$here"/src/*.h "$here/personality.json" "$here"/configure/* "$app"/!{Boot,Run} "$app/!Sprites"/* "$c/ossys.c" "$c/wimp.c" "$c/include/ossys.h" "$c"/include/ossys/*.h \
    || [ ! -f "$work/bin/beeb" ] || [ ! -f "$stage/bin/beeb" ] || [ ! -f "$apps/!BBCMicro/!Run" ] \
    || [ ! -f "$out/usr/lib/personalities/bbc.json" ]; then
  "$repo/toolchains/musl/ossys-cc" -O2 -ossys-jit -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation -Werror -Wl,--strip-all \
    -I"$c/include" -o "$work/bin/beeb" "${srcs[@]}" "$c/ossys.c" "$c/wimp.c" -lm
  # Marked as the personality bbc's program: a custom section "ossys.confine" holding its name, appended (17
  # bytes: section id 0, the size 17, the name's length 13, the name, then "bbc").
  printf '\000\021\015ossys.confinebbc' >> "$work/bin/beeb"
  rm -rf "$stage" "$apps" && mkdir -p "$apps"
  install -D -m 755 "$work/bin/beeb" "$stage/bin/beeb"
  install -D -m 644 "$here/personality.json" "$out/usr/lib/personalities/bbc.json"
  # Configure ▸ BBC Micro, the section the manifest names (desktop.configure), and its picture.
  install -D -m 644 -t "$stage/configure" "$here/configure/Configure.json" "$here/configure/personality_bbc.svg"
  cp -R "$app" "$apps/"
  mark_built beeb
  echo "port: beeb -> /usr/systems/bbc/bin/beeb (staged in $stage)"
fi

if [ "${1:-}" = --native ]; then
  mkdir -p "$work/native"
  gcc -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation -Werror -o "$work/native/beeb" "${srcs[@]}"
  node "$here/tools/asm6502.ts" "$here/roms/testrom.s" "$work/testrom.bin"
  echo "built $work/native/beeb and $work/testrom.bin"
fi
