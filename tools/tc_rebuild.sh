#!/bin/bash
# tc_rebuild.sh — rebuild the ZEROOS cross-boot toolchain from GitHub sources only.
# Sandbox network allows: github.com, codeload.github.com, api.github.com, pypi, npm.
# Produces: grub-mkrescue + xorriso + qemu-system-x86_64 (+ autotools bootstrap).
# Layout:   /tmp/tc/prefix  (install prefix)   /tmp/tc/src  (sources)
set -euo pipefail

PREFIX=/tmp/tc/prefix
SRC=/tmp/tc/src
NPROC="$(nproc 2>/dev/null || echo 4)"
export PATH="$PREFIX/bin:$PATH"
export PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig:$PREFIX/lib/x86_64-linux-gnu/pkgconfig:$PREFIX/share/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export LD_LIBRARY_PATH="$PREFIX/lib:$PREFIX/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
# Header checks that do not go through pkg-config (libisoburn's configure)
# must still see the prefix.
export CPPFLAGS="-I$PREFIX/include ${CPPFLAGS:-}"
export LDFLAGS="-L$PREFIX/lib -L$PREFIX/lib/x86_64-linux-gnu ${LDFLAGS:-}"
# gcc12 is lenient, but keep a safety net for2015-era C.
export CFLAGS="${CFLAGS:-} -O2 -Wno-error=implicit-function-declaration -Wno-error=incompatible-pointer-types -Wno-error=int-conversion"

mkdir -p "$PREFIX" "$SRC"
cd "$SRC"

say() { printf '\n===== [%s] %s =====\n' "$(date +%T)" "$*"; }

have() { command -v "$1" >/dev/null 2>&1; }

clone() { # clone <owner/repo> <ref-or-empty> [dir]
    local repo="$1" ref="${2:-}" dir="${3:-$(basename "$1")}"
    if [ ! -d "$SRC/$dir/.git" ]; then
        git clone --quiet "https://github.com/$repo.git" "$SRC/$dir"
    fi
    if [ -n "$ref" ]; then
        git -C "$SRC/$dir" checkout --quiet "$ref" 2>/dev/null || {
            git -C "$SRC/$dir" fetch --quiet origin "$ref"
            git -C "$SRC/$dir" checkout --quiet "$ref"
        }
    fi
}

# Re-stamp generated files (git checkouts give every file the same fresh
# mtime, so make would try to regenerate maintainer files with tools that do
# not exist yet) and apply the glibc>=2.33/2.34 gnulib compatibility patches.
# Ordering matters: aclocal.m4 → configure → Makefile.in → info, one sleep
# apart, and source macro files (m4/*.m4, configure.ac, Makefile.am) are never
# touched. Safe to call repeatedly - every patch below is idempotent.
patch_and_stamp() {
        find . -name aclocal.m4 -not -path './.git/*' -exec touch {} + 2>/dev/null || true
        sleep 1
        find . \( -name configure -o -name 'config.h.in*' -o -name 'config.hin*' \
               -o -name config.guess -o -name config.sub \) \
             -not -path './.git/*' -exec touch {} + 2>/dev/null || true
        sleep 1
        find . -name 'Makefile.in*' -not -path './.git/*' -exec touch {} + 2>/dev/null || true
        sleep 1
        find . \( -name '*.info' -o -name '*.info-[0-9]' -o -name 'stamp-*' \
               -o -name '*.1' -o -name '*.3' -o -name '*.5' -o -name '*.7' \
               -o -name '*.dvi' -o -name '*.ps' -o -name '*.pdf' \) \
             -not -path './.git/*' -exec touch {} + 2>/dev/null || true
        # glibc >= 2.34 defines SIGSTKSZ as sysconf(_SC_SIGSTKSZ), which the
        # preprocessor cannot evaluate in #if/#elif. Neutralise those tests
        # (runtime uses of SIGSTKSZ stay untouched and keep working).
        grep -rl 'SIGSTKSZ' --include='*.c' --include='*.h' . 2>/dev/null | \
            while IFS= read -r f; do
                # Only rewrite SIGSTKSZ in comparison positions; leave
                # `#ifndef SIGSTKSZ` / `defined(SIGSTKSZ)` identifier uses.
                sed -i -E '/^[[:space:]]*#(el)?if/ s/SIGSTKSZ([[:space:]]*[<>])/16384\1/g' "$f"
            done || true
        # Old gnulib freadahead.c wants glibc's private _IO_freadahead, which
        # modern glibc no longer exposes; a "no buffered data" stub is
        # semantically safe (it only feeds stdin-flush heuristics).
        if grep -rq 'Please port gnulib freadahead' . 2>/dev/null; then
            find . -name 'freadahead.c' -not -path './.git/*' | while IFS= read -r f; do
                cat > "$f" <<'FAHEAD'
#include <config.h>
#include <stddef.h>
#include <stdio.h>
size_t
freadahead (FILE *fp)
{
  (void) fp;
  return 0;
}
FAHEAD
            done
        fi
        # glibc >= 2.33 dropped the _IO_ftrylockfile marker macro that old
        # gnulib fseeko.c/fpurge.c use to recognise glibc FILE internals;
        # teach those platform tests about __GLIBC__ as well.
        grep -rl 'defined _IO_ftrylockfile || __GNU_LIBRARY__ == 1' \
             --include='*.c' . 2>/dev/null | while IFS= read -r f; do
            sed -i 's/defined _IO_ftrylockfile || __GNU_LIBRARY__ == 1/defined _IO_ftrylockfile || __GNU_LIBRARY__ == 1 || defined __GLIBC__/' "$f"
        done || true
        # glibc >= 2.33 also hides the _IO_IN_BACKUP flag constant; restore it
        # for the gnulib stdio files that still test it (value from libio.h).
        grep -rl '_IO_IN_BACKUP' --include='*.c' . 2>/dev/null | while IFS= read -r f; do
            if ! grep -q 'ZEROOS-IO-COMPAT' "$f"; then
                tmpf="$(mktemp)"
                printf '%s\n' '/* ZEROOS-IO-COMPAT */' \
                    '#ifndef _IO_IN_BACKUP' '# define _IO_IN_BACKUP 0x100' '#endif' > "$tmpf"
                cat "$f" >> "$tmpf" && mv "$tmpf" "$f"
            fi
        done || true
}

build_autotools() { # build_autotools <dir> [extra configure args...]
    local dir="$1"; shift
    say "configure/make/install: $dir"
    (
        cd "$SRC/$dir"
        if [ ! -f config.status ] || [ ! -f Makefile ]; then
            ./configure --prefix="$PREFIX" "$@"
        fi
        # automake git builds generate t/testsuite-part.am during `make`, but
        # its freshness forces a Makefile.in rebuild that itself needs
        # bin/automake (a chicken/egg). Pre-generate the exact dependency as a
        # writable file before stamping Makefile.in newer than it.
        if [ "$dir" = automake ] && [ -x ./gen-testsuite-part ]; then
            perl ./gen-testsuite-part --srcdir . > t/testsuite-part.am.tmp
            mv -f t/testsuite-part.am.tmp t/testsuite-part.am
        fi
        # libtool ships aclocal.m4 generated by automake 1.13; automake 1.14
        # refuses that version mismatch when it regenerates libltdl/Makefile.in
        # (which happens because Makefile.am is rebuilt from Makefile.inc).
        # The documented fix is exactly what the error asks for: recreate
        # aclocal.m4 with our aclocal first.
        if [ "$dir" = libtool ]; then
            # libtool is two-tier: the top tree and the semi-standalone
            # libltdl/ subproject each carry their own aclocal.m4 (1.13.3
            # vintage). Regenerate both so automake 1.14's version check
            # passes wherever it runs.
            aclocal -I m4 || aclocal
            (cd libltdl && aclocal)
        fi
        patch_and_stamp
        make -j"$NPROC"
        make install
    )
}

fail() { say "FAILED: $*"; exit 1; }

# ---------------------------------------------------------------- stage A: pip
if ! have meson || ! have ninja || ! have cmake || ! python3 -c 'import packaging' 2>/dev/null; then
    say "pip: meson ninja cmake packaging"
    pip3 install --quiet --break-system-packages meson ninja cmake packaging || fail "pip meson/ninja/cmake/packaging"
fi
have meson && have ninja && have cmake || fail "pip tools missing"
say "meson $(meson --version) ninja $(ninja --version) cmake $(cmake --version | head -1)"

# help2man is absent from the sandbox; GNU projects only use it to render man
# pages from --help output, so a minimal valid stub keeps `make install` happy.
mkdir -p "$PREFIX/bin"
if ! have help2man; then
    cat > "$PREFIX/bin/help2man" <<'STUB'
#!/bin/bash
# ZEROOS-STUB help2man
name="unknown"; out=""
while [ $# -gt 0 ]; do
  case "$1" in
    --name) name="$2"; shift 2;;
    -o) out="$2"; shift 2;;
    *) shift;;
  esac
done
[ -z "$out" ] && exit 0
printf '.TH %s 1\n.SH NAME\n%s - generated stub man page\n' "$name" "$name" > "$out"
exit 0
STUB
    chmod +x "$PREFIX/bin/help2man"
fi

# Same story for texinfo's makeinfo: docs-only, so an output-capturing stub is
# enough (the grub stage re-uses this marker via ZEROOS-STUB).
if [ ! -x "$PREFIX/bin/makeinfo" ]; then
    cat > "$PREFIX/bin/makeinfo" <<'STUB'
#!/bin/bash
# ZEROOS-STUB makeinfo
out=""
while [ $# -gt 0 ]; do
  case "$1" in
    -o|--output) out="$2"; shift 2;;
    --output=*) out="${1#*=}"; shift;;
    *) shift;;
  esac
done
[ -n "$out" ] && : > "$out"
exit 0
STUB
    chmod +x "$PREFIX/bin/makeinfo"
    cp "$PREFIX/bin/makeinfo" "$PREFIX/bin/texi2any"
fi

# ------------------------------------------------- stage B: autotools bootstrap
if ! have m4; then
    clone Distrotech/m4
    build_autotools m4 || fail "m4"
fi
if ! have autoconf; then
    clone Distrotech/autoconf
    build_autotools autoconf || fail "autoconf"
fi
if ! have automake; then
    clone Distrotech/automake distrotech-automake-1.14 automake
    build_autotools automake || fail "automake"
fi
# Downstream projects hard-code the exact automake/autoconf version their
# configure was generated with (e.g. `automake-1.13` in libtool's
# Makefile). Point every common versioned name at the tools we built.
for v in 1.9 1.10 1.11 1.12 1.13 1.14 1.15 1.16 1.17; do
    [ -e "$PREFIX/bin/automake-$v" ] || ln -s automake "$PREFIX/bin/automake-$v"
    [ -e "$PREFIX/bin/aclocal-$v" ] || ln -s aclocal "$PREFIX/bin/aclocal-$v"
done
for v in 2.59 2.61 2.65 2.69 2.71 2.72; do
    [ -e "$PREFIX/bin/autoconf-$v" ] || ln -s autoconf "$PREFIX/bin/autoconf-$v"
    [ -e "$PREFIX/bin/autoheader-$v" ] || ln -s autoheader "$PREFIX/bin/autoheader-$v"
    [ -e "$PREFIX/bin/autom4te-$v" ] || ln -s autom4te "$PREFIX/bin/autom4te-$v"
done
if ! have libtoolize; then
    clone Distrotech/libtool
    build_autotools libtool || fail "libtool"
fi
if ! have flex; then
    clone Distrotech/flex
    build_autotools flex || fail "flex"
fi
if ! have bison; then
    clone Distrotech/bison
    build_autotools bison || fail "bison"
fi
if ! have pkg-config; then
    clone Distrotech/pkg-config
    build_autotools pkg-config --with-internal-glib || fail "pkg-config"
fi
if ! have gettext || ! have autopoint; then
    clone Distrotech/gettext
    build_autotools gettext || fail "gettext"
fi
if ! have mformat; then
    clone Distrotech/mtools
    build_autotools mtools || fail "mtools"
fi
say "autotools chain OK: $(autoconf --version | head -1) / $(automake --version | head -1)"

# ----------------------------------------------------------------- stage C: libs
# grub's genmoddep.awk needs gawk's asorti(); mawk cannot run it.
if ! have gawk; then
    clone Distrotech/gawk
    build_autotools gawk || fail "gawk"
fi

if [ ! -f "$PREFIX/lib/libz.so" ] && [ ! -f "$PREFIX/lib64/libz.so" ]; then
    say "zlib"
    clone madler/zlib
    (cd "$SRC/zlib" && ./configure --prefix="$PREFIX" && make -j"$NPROC" && make install) || fail "zlib"
fi

if ! pkg-config --exists libffi; then
    say "libffi"
    clone libffi/libffi
    (
        cd "$SRC/libffi"
        [ -f configure ] || ./autogen.sh
        ./configure --prefix="$PREFIX" --libdir="$PREFIX/lib"
        make -j"$NPROC"
        make install
    ) || fail "libffi"
fi

if ! pkg-config --exists libpcre2-8; then
    say "pcre2 (cmake)"
    clone PCRE2Project/pcre2 pcre2-10.43
    (
        cd "$SRC/pcre2"
        cmake -S . -B build-cm -DCMAKE_INSTALL_PREFIX="$PREFIX" -DBUILD_SHARED_LIBS=ON \
              -DPCRE2_BUILD_TESTS=OFF -DPCRE2_BUILD_PCRE2_8=ON
        cmake --build build-cm -j"$NPROC"
        cmake --install build-cm
    ) || fail "pcre2"
fi

if ! pkg-config --exists pixman-1; then
    say "pixman"
    clone Distrotech/pixman
    build_autotools pixman || fail "pixman"
fi

# ------------------------------------------------------------------ stage D: glib
if ! pkg-config --exists glib-2.0; then
    say "glib2.80.5"
    clone GNOME/glib 2.80.5
    # gvdb is a meson subproject normally fetched from gitlab.gnome.org (blocked) → github pin.
    if [ ! -d "$SRC/glib/subprojects/gvdb" ]; then
        clone desmondcheong/gvdb 58e0220 gvdb
        cp -r "$SRC/gvdb" "$SRC/glib/subprojects/gvdb"
    fi
    (
        cd "$SRC/glib"
        # xattr=false avoids libselinux; nls disabled avoids gettext runtime deps.
        if ! meson setup builddir --prefix="$PREFIX" -Dxattr=false -Dnls=disabled \
                -Dman=false -Dgtk_doc=false -Dintrospection=disabled -Dtests=false; then
            rm -rf builddir
            meson setup builddir --prefix="$PREFIX" -Dxattr=false -Dnls=disabled \
                -Dman=false -Dgtk_doc=false -Dintrospection=disabled || fail "glib meson setup"
        fi
        meson compile -C builddir -j "$NPROC"
        meson install -C builddir
    ) || fail "glib"
fi
pkg-config --exists glib-2.0 || fail "glib not found via pkg-config"

# ------------------------------------------------------------------ stage E: qemu
if ! have qemu-system-x86_64; then
    say "qemu (x86_64-softmmu only)"
    clone qemu/qemu v11.1.4 qemu || fail "qemu clone/tag v11.1.4"
    (
        cd "$SRC/qemu"
        # Pre-place github mirrors for wraps that pin blocked gitlab hosts.
        if [ ! -d subprojects/keycodemapdb ]; then
            git clone --quiet https://github.com/qemu/keycodemapdb.git subprojects/keycodemapdb
        fi
        # meson resolves subproject('dtc') through dtc.wrap (gitlab.com/qemu-
        # project, blocked) → mirror the repo from github under the wrap's own
        # directory name so the fetch is skipped.
        if [ ! -d subprojects/dtc ]; then
            if [ -d subprojects/libfdt ]; then
                mv subprojects/libfdt subprojects/dtc
            else
                git clone --quiet https://github.com/dgibson/dtc.git subprojects/dtc
            fi
        fi
        if [ ! -d subprojects/berkeley-softfloat-3 ]; then
            git clone --quiet https://github.com/ucb-bar/berkeley-softfloat-3.git subprojects/berkeley-softfloat-3
        fi
        # tests/fp also requires berkeley-testfloat-3 (wrap pins gitlab too).
        # A previous failed fetch may have left an empty initialised repo
        # behind, so re-clone whenever the meson glue is missing.
        if [ ! -d subprojects/berkeley-testfloat-3 ] || \
           [ ! -f subprojects/berkeley-testfloat-3/meson.build ]; then
            rm -rf subprojects/berkeley-testfloat-3
            git clone --quiet https://github.com/ucb-bar/berkeley-testfloat-3.git subprojects/berkeley-testfloat-3
        fi
        if [ ! -f subprojects/berkeley-testfloat-3/.zeroos-pkgfiles ]; then
            cp -r subprojects/packagefiles/berkeley-testfloat-3/. subprojects/berkeley-testfloat-3/
            touch subprojects/berkeley-testfloat-3/.zeroos-pkgfiles
        fi
        # The softfloat wrap normally applies qemu's vendored meson.build from
        # subprojects/packagefiles/; a pre-placed directory skips the wrap, so
        # copy that glue in by hand (it exports libsoftfloat_dep). A marker
        # keeps the copy from touching mtimes on every run (meson would then
        # regenerate and rebuild the world).
        if [ ! -f subprojects/berkeley-softfloat-3/.zeroos-pkgfiles ]; then
            cp -r subprojects/packagefiles/berkeley-softfloat-3/. subprojects/berkeley-softfloat-3/
            touch subprojects/berkeley-softfloat-3/.zeroos-pkgfiles
        fi
        # Feature names change between qemu releases: vhost-vsock, vhost-scsi,
        # sheepdog and nls no longer exist in v11 and are rejected as unknown.
        ./configure --prefix="$PREFIX" \
            --target-list=x86_64-softmmu \
            --disable-docs --disable-gtk --disable-sdl --disable-spice \
            --disable-slirp --disable-libssh --disable-gnutls --disable-nettle \
            --disable-gcrypt --disable-curl --disable-cap-ng --disable-attr \
            --disable-vhost-net \
            --disable-tpm --disable-libnfs --disable-libiscsi --disable-rbd \
            --disable-tools --disable-guest-agent \
            --disable-werror --disable-kvm
        ninja -C build qemu-system-x86_64
        # `ninja install` depends on meson's `all`, which drags in qemu's fp
        # tests (they do not compile against this testfloat mirror). Install
        # without rebuilding and compile any missing generated file on demand.
        for _i in $(seq 1 40); do
            if _err="$(meson install -C build --no-rebuild 2>&1)"; then
                break
            fi
            _miss="$(printf '%s\n' "$_err" | sed -n "s/.*File '\(.*\)' could not be found.*/\1/p" | head -1 || true)"
            if [ -z "$_miss" ]; then
                printf '%s\n' "$_err"
                exit 1
            fi
            ninja -C build "$_miss"
        done
        meson install -C build --no-rebuild
    ) || fail "qemu"
fi
have qemu-system-x86_64 || fail "qemu-system-x86_64 missing after build"

# ----------------------------------------------------------------- stage F: grub
# The guard must cover the platform modules too: grub-mkrescue installs
# before grub-core, so a mid-install failure leaves the binary present but
# the ISO tooling useless.
if ! have grub-mkrescue || ! ls "$PREFIX"/lib/grub/i386-pc/*.mod >/dev/null 2>&1; then
    say "grub 2.12 (pc platform)"
    clone rhboot/grub2 grub-2.12 grub2 || fail "grub clone tag grub-2.12"
    clone coreutils/gnulib "" gnulib || fail "gnulib"
    # makeinfo/texinfo missing from sandbox → stub (docs only).
    if [ ! -x "$PREFIX/bin/makeinfo" ] || grep -q 'ZEROOS-STUB' "$PREFIX/bin/makeinfo" 2>/dev/null; then
        cat > "$PREFIX/bin/makeinfo" <<'STUB'
#!/bin/bash
# ZEROOS-STUB: grub build only needs texinfo to "succeed"; produce empty output.
out=""
while [ $# -gt 0 ]; do
  case "$1" in
    -o|--output) out="$2"; shift 2;;
    --output=*) out="${1#*=}"; shift;;
    *) shift;;
  esac
done
[ -n "$out" ] && : > "$out"
exit 0
STUB
        chmod +x "$PREFIX/bin/makeinfo"
        cp "$PREFIX/bin/makeinfo" "$PREFIX/bin/texi2any"
    fi
    (
        cd "$SRC/grub2"
        export GNULIB_SRCDIR="$SRC/gnulib"
        if [ ! -f configure ]; then
            if [ -x ./bootstrap ]; then
                ./bootstrap --skip-po || ./bootstrap || true
            fi
            if [ ! -f configure ]; then
                ./autogen.sh || true
            fi
        fi
        [ -f configure ] || { echo "grub: configure generation failed"; exit 1; }
        ./configure --prefix="$PREFIX" --disable-werror --disable-nls \
            --disable-grub-mkfont --disable-grub-themes --disable-efiemu \
            --with-platform=pc
        make -j"$NPROC"
        make install
    ) || fail "grub"
fi
have grub-mkrescue || fail "grub-mkrescue missing after build"
ls "$PREFIX"/lib/grub/i386-pc/*.mod >/dev/null 2>&1 || fail "grub i386-pc modules missing after build"

# -------------------------------------------------------------- stage G: xorriso
if ! have xorriso; then
    say "xorriso stack (libburn → libisofs → libisoburn → xorriso)"
    clone deepin-community/libburn
    clone deepin-community/libisofs
    clone deepin-community/libisoburn
    clone Distrotech/xorriso
    for d in libburn libisofs libisoburn xorriso; do
        build_autotools "$d" || fail "$d"
    done
fi
have xorriso || fail "xorriso missing after build"

say "TOOLCHAIN COMPLETE"
echo "PATH=$PREFIX/bin"
for t in qemu-system-x86_64 grub-mkrescue xorriso mformat autoconf automake meson ninja; do
    printf '  %-22s %s\n' "$t" "$(command -v "$t" || echo MISSING)"
done
