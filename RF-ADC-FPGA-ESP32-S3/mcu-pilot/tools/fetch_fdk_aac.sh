#!/bin/sh
set -eu

# Last verified 2026-09-02. Pinning a commit keeps decoder results and MCU
# timing reproducible even when mstorsjo/fdk-aac master advances.
revision=7c83d08002332b2730c845eec3497e6bf585dd28
script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
pilot_dir=$(dirname "$script_dir")
destination="${FDK_AAC_DIR:-$pilot_dir/third_party/fdk-aac}"

if test -d "$destination/.git"; then
  actual=$(git -C "$destination" rev-parse HEAD)
  if test "$actual" != "$revision"; then
    printf '%s\n' "fdk-aac exists at unexpected revision $actual" >&2
    printf '%s\n' "expected $revision; move it aside or set FDK_AAC_DIR" >&2
    exit 1
  fi
  if test -n "$(git -C "$destination" status --porcelain --untracked-files=no)"; then
    printf '%s\n' "fdk-aac checkout has local modifications: $destination" >&2
    exit 1
  fi
  printf '%s\n' "fdk-aac already pinned at $revision"
  exit 0
fi

if test -e "$destination"; then
  printf '%s\n' "unmanaged fdk-aac path already exists: $destination" >&2
  printf '%s\n' "move it aside or set FDK_AAC_DIR to an empty destination" >&2
  exit 1
fi

mkdir -p "$(dirname "$destination")"
git clone https://github.com/mstorsjo/fdk-aac.git "$destination"
git -C "$destination" checkout --detach "$revision"
printf '%s\n' "fetched fdk-aac $revision into $destination"
