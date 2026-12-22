# Version is injected by packaging/rpm/Makefile via `zfr version`.
# RPM Version cannot contain '-'; use `zfr version -r` (hyphens → '_').
# srcversion is the unsanitized Meson/git version and names the tarball.
%{!?version:%global version 0.0.0}
%{!?srcversion:%global srcversion %{version}}

Name:           ecc2
Version:        %{version}
Release:        1%{?dist}
Summary:        Sector-aligned byte-interleaved BCH forward error correction tool

License:        AGPL-3.0-or-later
URL:            https://github.com/lenik/ecc2
Packager:       Lenik <ecc2@bodz.net>
Source0:        %{name}-%{srcversion}.tar.xz

BuildRequires:  meson
BuildRequires:  ninja-build
BuildRequires:  pkgconf
BuildRequires:  asciidoctor
BuildRequires:  gettext

%description
ecc2 generates, verifies, and repairs single-file BCH forward error
correction sidecars (<file>.ecc2) aligned to 4 KiB physical sectors.
Using GF(2^16) byte-interleaved BCH codes, XXH3-64 block fingerprints,
word-parallel lookup tables, and multi-core scheduling, it protects disk
images and SD card cold backups against bit-rot and localized burst errors.

%prep
%setup -q -n %{name}-%{srcversion}

%build
meson setup build \
    --prefix=%{_prefix} \
    --bindir=%{_bindir} \
    --datadir=%{_datadir} \
    --mandir=%{_mandir} \
    --sysconfdir=%{_sysconfdir} \
    --localstatedir=%{_localstatedir} \
    --buildtype=plain
meson compile -C build

%install
meson install -C build --destdir=%{buildroot}

%files
%{_bindir}/ecc2
%{_datadir}/bash-completion/completions/ecc2
%{_datadir}/file/*
%{_datadir}/mime/*
%{_datadir}/locale/*/LC_MESSAGES/ecc2.mo
%{_mandir}/man1/ecc2.1*
%{_datadir}/doc/%{name}/

%post
MAGIC_MARK_BEGIN="# >>> ecc2 magic (managed by ecc2 package)"
MAGIC_MARK_END="# <<< ecc2 magic"
ETC_MAGIC=/etc/magic
PKG_MAGIC=%{_datadir}/file/magic/ecc2
if [ -f "$PKG_MAGIC" ]; then
    if [ ! -e "$ETC_MAGIC" ]; then
        printf '# Magic local data for file(1) command.\n' >"$ETC_MAGIC"
    fi
    if grep -qF "$MAGIC_MARK_BEGIN" "$ETC_MAGIC" 2>/dev/null; then
        tmp=$(mktemp)
        awk -v b="$MAGIC_MARK_BEGIN" -v e="$MAGIC_MARK_END" '
            $0 == b { skip=1; next }
            $0 == e { skip=0; next }
            !skip { print }
        ' "$ETC_MAGIC" >"$tmp"
        {
            cat "$tmp"
            printf '\n%s\n' "$MAGIC_MARK_BEGIN"
            cat "$PKG_MAGIC"
            printf '%s\n' "$MAGIC_MARK_END"
        } >"$ETC_MAGIC"
        rm -f "$tmp"
    else
        printf '\n%s\n' "$MAGIC_MARK_BEGIN" >>"$ETC_MAGIC"
        cat "$PKG_MAGIC" >>"$ETC_MAGIC"
        printf '%s\n' "$MAGIC_MARK_END" >>"$ETC_MAGIC"
    fi
fi

%preun
if [ "$1" -eq 0 ] && [ -f /etc/magic ]; then
    MAGIC_MARK_BEGIN="# >>> ecc2 magic (managed by ecc2 package)"
    MAGIC_MARK_END="# <<< ecc2 magic"
    if grep -qF "$MAGIC_MARK_BEGIN" /etc/magic 2>/dev/null; then
        tmp=$(mktemp)
        awk -v b="$MAGIC_MARK_BEGIN" -v e="$MAGIC_MARK_END" '
            $0 == b { skip=1; next }
            $0 == e { skip=0; next }
            !skip { print }
        ' /etc/magic >"$tmp"
        mv "$tmp" /etc/magic
    fi
fi

%changelog
* Thu Aug 20 2026 Lenik <ecc2@bodz.net>
- Align spec with debian/control (Meson, AGPL-3.0-or-later).
- Version comes from `zfr version`, the same method meson.build uses.
