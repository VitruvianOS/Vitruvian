#!/bin/sh

# Blob manifest generator.
# Copyright 2026, Dario Casalinuovo. All rights reserved.

# One line per blob recorded for the image currently being built; fields
# separated by '|': name, source_kind, source, licence_status and
# offset_sectors (empty for a blob placed as a file on a filesystem
# partition). record sanitises on the way in, so a line always splits back
# into exactly these five fields.
_BLOB_MANIFEST_ENTRIES=""

# Start a fresh record for the next image.
blob_manifest_reset() {
    _BLOB_MANIFEST_ENTRIES=""
}

# blob_manifest_record <name> <source_kind> <source> <licence_status> [offset_sectors]
# licence_status is free / debian-non-free-firmware / vendor-proprietary /
# unverified; unverified until someone has actually checked.
blob_manifest_record() {
    _bm_name="$(printf '%s' "$1" | tr '\n\r|' '  /')"
    _bm_kind="$(printf '%s' "$2" | tr '\n\r|' '  /')"
    _bm_src="$(printf '%s' "$3" | tr '\n\r|' '  /')"
    _bm_lic="$(printf '%s' "$4" | tr '\n\r|' '  /')"
    _bm_off="$(printf '%s' "${5:-}" | tr '\n\r|' '  /')"
    case "$_bm_off" in ''|*[!0-9]*) _bm_off="" ;; esac
    [ -n "$_bm_name" ] && [ -n "$_bm_kind" ] || return 0
    if [ -n "$_BLOB_MANIFEST_ENTRIES" ]; then
        _BLOB_MANIFEST_ENTRIES="$_BLOB_MANIFEST_ENTRIES
$_bm_name|$_bm_kind|$_bm_src|$_bm_lic|$_bm_off"
    else
        _BLOB_MANIFEST_ENTRIES="$_bm_name|$_bm_kind|$_bm_src|$_bm_lic|$_bm_off"
    fi
}

# Quote a value for a JSON string body (record has already flattened
# newlines and '|' out of every field).
_bm_json() {
    printf '%s' "$1" | sed -e 's/\\/\\\\/g' -e 's/"/\\"/g'
}

# blob_manifest_emit <output_dir> <image_path> <board> <arch> <generated_by>
# Writes blob-manifest.json beside the image with its .sha256 sidecar when
# at least one blob was recorded for it, and writes nothing otherwise.
blob_manifest_emit() {
    _bm_dir="$1"
    _bm_image="$2"
    _bm_board="$3"
    _bm_arch="$4"
    _bm_by="$5"

    if [ -z "$_BLOB_MANIFEST_ENTRIES" ]; then
        log_info "Blob manifest: none written for $(basename "$_bm_image") (no blobs injected)"
        return 0
    fi

    mkdir -p "$_bm_dir" || { log_error "blob manifest: cannot create $_bm_dir"; return 1; }
    _bm_file="$_bm_dir/blob-manifest.json"
    _bm_count="$(printf '%s\n' "$_BLOB_MANIFEST_ENTRIES" | grep -c .)"

    {
        printf '{\n'
        printf '  "schema": "vos.blob-manifest/1",\n'
        printf '  "image": "%s",\n' "$(_bm_json "$(basename "$_bm_image")")"
        printf '  "board": "%s",\n' "$(_bm_json "$_bm_board")"
        printf '  "arch": "%s",\n' "$(_bm_json "$_bm_arch")"
        printf '  "generated_by": "%s",\n' "$(_bm_json "$_bm_by")"
        printf '  "blobs": [\n'
        _bm_first=1
        printf '%s\n' "$_BLOB_MANIFEST_ENTRIES" | while IFS='|' read -r _n _k _s _l _o; do
            [ -n "$_n" ] || continue
            [ "$_bm_first" = 1 ] || printf ',\n'
            _bm_first=0
            printf '    {\n'
            printf '      "name": "%s",\n' "$(_bm_json "$_n")"
            printf '      "source_kind": "%s",\n' "$(_bm_json "$_k")"
            printf '      "source": "%s",\n' "$(_bm_json "$_s")"
            printf '      "licence_status": "%s"' "$(_bm_json "$_l")"
            if [ -n "$_o" ]; then
                printf ',\n      "offset_sectors": %s' "$_o"
            fi
            printf '\n    }'
        done
        printf '\n  ]\n'
        printf '}\n'
    } > "$_bm_file" || { log_error "blob manifest: cannot write $_bm_file"; return 1; }

    ( cd "$_bm_dir" && sha256sum blob-manifest.json > blob-manifest.json.sha256 ) \
        || { log_error "blob manifest: cannot write $_bm_file.sha256"; return 1; }

    log_info "Blob manifest written: $_bm_file ($_bm_count blobs, sha256 sidecar)"
    _BLOB_MANIFEST_ENTRIES=""
}
