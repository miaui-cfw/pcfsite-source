#!/bin/sh
# PC Fútbol 4.0 for the RG35XX (MiaUI/MinUI). Everything is relative to this repository: the translator and the
# platform are in core/ (every change behind RG35XX, or PCF7_RG35XX=1 in the translator), this kit in rg35xx/.
#
#   build.sh setup      core/.venv for the translator (capstone, pefile)
#   build.sh gen        the lean C (PCF7_RG35XX=1 recomp/build.py) of each program -> core/build/pcf4-rg35xx/gen*
#   build.sh arm        configure + build -> rg35xx/build/arm/pcf4, pcf4-pcmanag… (and *.stripped)
#                       No logging at all; TRAZA=1: the test build (log, PCF7_STATS, PCF7_SCRIPT…) -> build/arm-traza
#   build.sh release    gen + arm + the pak -> rg35xx/build/pak/PC Futbol 4.pak (the four stripped programs,
#                       FUTBOL4/ from your work folder, README; MiaUI supplies the pak's launch.sh)
#
# Settings (environment):
#   PCF4_WORK        your PC Fútbol 4.0 work folder (default ~/pcf4-work, as in core/juegos/pcf4/juego.json):
#                    bin/<program>.exe (the DOS programs converted to PE by core/tools/le2pe.py) for gen, and
#                    game/FUTBOL4 (the installed game) for release. Nothing in it is written. Not in this repo.
#   PROGS            the programs to translate (default: pcfutbol pcmanag promanag historia)
#   GEN_OPT          optimization of the translated C (default -O2; the platform is always -O3)
#   TRAZA=1          the test build
#   TOOLCHAIN_IMAGE  the Docker image with the RG35XX toolchain in /opt/rg35xx, CMake and Ninja (default koriki-soh)
#   NATIVE=1         build without Docker: /opt/rg35xx, cmake and ninja installed on this machine
set -e
K=$(cd "$(dirname "$0")" && pwd)         # this kit (rg35xx/)
R=$(dirname "$K")                        # the repository root
C="$R/core"
PCF4_WORK=${PCF4_WORK:-"$HOME/pcf4-work"}
PROGS=${PROGS:-"pcfutbol pcmanag promanag historia"}
GEN_OPT=${GEN_OPT:-"-O2"}
TOOLCHAIN_IMAGE=${TOOLCHAIN_IMAGE:-koriki-soh}
STRIP=/opt/rg35xx/bin/arm-buildroot-linux-gnueabihf-strip
cd "$K"

die() { echo "build.sh: $*" >&2; exit 1; }

# $1 runs in the toolchain with $ROOT = the repository root (/w in the container), from $ROOT/rg35xx
tc() {
  if [ -n "$NATIVE" ]; then
    [ -x "$STRIP" ] || die "NATIVE=1 needs the RG35XX toolchain in /opt/rg35xx"
    (cd "$K" && ROOT="$R" sh -c "$1")
  else
    command -v docker >/dev/null || die "docker not found (or use NATIVE=1 with the toolchain in /opt/rg35xx)"
    docker image inspect "$TOOLCHAIN_IMAGE" >/dev/null 2>&1 || die "no Docker image '$TOOLCHAIN_IMAGE' (TOOLCHAIN_IMAGE=...)"
    docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -e ROOT=/w -v "$R":/w -w /w/rg35xx "$TOOLCHAIN_IMAGE" sh -c "$1"
  fi
}

setup() {
  [ -x "$C/.venv/bin/python" ] || python3 -m venv "$C/.venv"
  "$C/.venv/bin/pip" install --quiet capstone pefile
  echo "core/.venv ready"
}

gen() {
  [ -x "$C/.venv/bin/python" ] || die "no core/.venv: run 'build.sh setup' first"
  [ -d "$PCF4_WORK" ] || die "no work folder '$PCF4_WORK' (set PCF4_WORK; see core/tools/README.md: instalar_nfo.py, le2pe.py)"
  for p in $PROGS; do
    [ -f "$PCF4_WORK/bin/$p.exe" ] || die "missing $PCF4_WORK/bin/$p.exe (the LE program converted by core/tools/le2pe.py)"
  done
  for p in $PROGS; do
    g=gen; [ "$p" = pcfutbol ] || g=gen-$p
    (cd "$C" && PCF7_RG35XX=1 PCF_JUEGO=pcf4 PCF7_TARGET=$p.exe PCF7_WORK="$PCF4_WORK" \
      PCF7_GEN="$C/build/pcf4-rg35xx/$g" .venv/bin/python recomp/build.py | grep -E "funciones traducidas")
  done
}

arm() {
  [ -f "$C/build/pcf4-rg35xx/gen/funcs.h" ] || die "no translated C in core/build/pcf4-rg35xx: run 'build.sh gen' first"
  B=build/arm; T=OFF; [ -n "$TRAZA" ] && { B=build/arm-traza; T=ON; }
  tc "set -e; mkdir -p $B; cd $B
    cmake -S \"\$ROOT/core\" -B . -G Ninja -DCMAKE_TOOLCHAIN_FILE=\"\$ROOT/rg35xx/rg35xx.cmake\" -DCMAKE_BUILD_TYPE=Release \
      -DPCF_JUEGO=pcf4 -DRG35XX=ON -DRG35XX_GEN_OPT='$GEN_OPT' -DRG35XX_TRAZA=$T >/dev/null
    ninja -j\$(nproc)
    for f in pcf4 pcf4-*; do case \$f in *.*) continue;; esac; [ -x \$f ] && $STRIP -o \$f.stripped \$f; done
    ls -l pcf4*"
}

release() {
  [ -d "$PCF4_WORK/game/FUTBOL4" ] || die "missing $PCF4_WORK/game/FUTBOL4 (the installed game: core/tools/instalar_nfo.py)"
  PROGS="pcfutbol pcmanag promanag historia"
  gen
  TRAZA= arm
  D="build/pak/PC Futbol 4.pak"
  rm -rf build/pak; mkdir -p "$D"
  for b in pcf4 pcf4-pcmanag pcf4-promanag pcf4-historia; do cp build/arm/$b.stripped "$D/$b"; done
  cp -R "$PCF4_WORK/game/FUTBOL4" "$D/"
  cp pak/README.md "$D/README.md"
  du -sh "$D"; ls -l "$D"
}

help() { sed -n '2,21p' "$K/build.sh" | sed 's/^# \{0,1\}//'; }

case "$1" in
  setup|gen|arm|release) "$1" ;;
  ""|-h|--help|help) help ;;
  *) help; die "unknown command '$1'" ;;
esac
