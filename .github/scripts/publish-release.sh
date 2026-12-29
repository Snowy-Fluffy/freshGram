#!/usr/bin/env bash
# Verifies the collected files and publishes them as one release.
# Reads TAG, SHA, PRERELEASE, DRAFT, GITHUB_REPOSITORY. Argument: directory.
set -euo pipefail

error() {
  echo "::error::$1"
  exit 1
}

cd "${1:?directory with the release files is required}"

required=(
  "freshGram-$TAG-full-source.tar.gz"
  SHA256SUMS-source
  freshGram-linux-x86_64.tar.gz
  freshGram-linux-aarch64.tar.gz
  freshGram.exe
  freshGram-arm64.exe
  freshGram-windows-portable.zip
  freshGram-windows-arm64-portable.zip
  freshGram-arm64.dmg
  freshGram-x64.dmg
)
# package_linux.sh only warns when one of these cannot be built.
optional=(
  freshGram.pacman
  freshGram.flatpak freshGram-aarch64.flatpak
  freshGram.AppImage freshGram-aarch64.AppImage
  freshGram.deb freshGram-aarch64.deb
  freshGram.rpm freshGram-aarch64.rpm
)

missing=()
for file in "${required[@]}"; do
  [ -s "$file" ] || missing+=("$file")
done
[ "${#missing[@]}" = 0 ] || error "Required release files are missing: ${missing[*]}"

skipped=()
for file in "${optional[@]}"; do
  [ -s "$file" ] || skipped+=("$file")
done
[ "${#skipped[@]}" = 0 ] || echo "::warning::Optional packages were not built: ${skipped[*]}"

for sums in SHA256SUMS*; do
  tr -d '\r' < "$sums" | sha256sum --check --strict --quiet || error "Checksum verification failed for $sums."
done

listed=$(cat SHA256SUMS* | tr -d '\r' | awk '{print $2}' | sed 's/^\*//; s#^\./##')

# Every file except the checksum lists must be covered by one of them.
for file in *; do
  case "$file" in SHA256SUMS*) continue ;; esac
  grep -Fxq -- "$file" <<< "$listed" \
    || error "$file has no checksum."
done

existing=$(gh api "repos/$GITHUB_REPOSITORY/git/matching-refs/tags/$TAG" \
  --jq "[.[] | select(.ref == \"refs/tags/$TAG\")] | length")
if [ "$existing" != 0 ]; then
  now=$(gh api "repos/$GITHUB_REPOSITORY/commits/tags/$TAG" --jq .sha)
  [ "$now" = "$SHA" ] || error "Tag $TAG moved from $SHA to $now during the build. Start a new release run."
fi

if ! gh release view "$TAG" --repo "$GITHUB_REPOSITORY" > /dev/null 2>&1; then
  flags=(--draft --target "$SHA" --title "freshGram $TAG" --generate-notes)
  [ "$PRERELEASE" != true ] || flags+=(--prerelease)
  gh release create "$TAG" --repo "$GITHUB_REPOSITORY" "${flags[@]}" \
    || error "Could not create the release. Push the tag yourself (git tag $TAG $SHA; git push origin $TAG), which starts a new run."
elif [ "$(gh release view "$TAG" --repo "$GITHUB_REPOSITORY" --json isDraft --jq .isDraft)" = true ]; then
  # A draft left by an earlier run must not create the tag at its old commit.
  gh release edit "$TAG" --repo "$GITHUB_REPOSITORY" --target "$SHA" --prerelease="$PRERELEASE"
fi

gh release upload "$TAG" --repo "$GITHUB_REPOSITORY" --clobber ./*

if [ "$DRAFT" != true ]; then
  gh release edit "$TAG" --repo "$GITHUB_REPOSITORY" --draft=false \
    || error "Files are uploaded to a draft, but publishing failed. Publish it on the Releases page."
fi
