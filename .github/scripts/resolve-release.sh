#!/usr/bin/env bash
# Validates a release request and decides which commit it is built from.
# Reads TAG, REF (optional), REPLACE, DEFAULT_SHA, GITHUB_REPOSITORY.
set -euo pipefail

error() {
  echo "::error::$1"
  exit 1
}

if ! [[ "$TAG" =~ ^v([0-9]+\.[0-9]+\.[0-9]+)(\.[0-9]+)?(-(alpha|beta|rc)(\.?[0-9]+)?)?$ ]]; then
  error "Invalid tag '$TAG'. Use vX.Y.Z, vX.Y.Z.N or vX.Y.Z-beta.N (also -alpha, -rc)."
fi

prerelease=false
if [ -n "${BASH_REMATCH[2]}" ] || [ -n "${BASH_REMATCH[3]}" ]; then
  prerelease=true
fi

commit_of() {
  gh api "repos/$GITHUB_REPOSITORY/commits/$1" --jq .sha
}

# matching-refs returns an empty list for a missing tag and fails on real errors.
existing=$(gh api "repos/$GITHUB_REPOSITORY/git/matching-refs/tags/$TAG" \
  --jq "[.[] | select(.ref == \"refs/tags/$TAG\")] | length")

if [ "$existing" != 0 ]; then
  sha=$(commit_of "tags/$TAG")
  if [ -n "${REF:-}" ]; then
    wanted=$(commit_of "$REF") || error "Ref '$REF' does not exist."
    [ "$wanted" = "$sha" ] || error "Tag $TAG already points to $sha, not to '$REF'. Use a new tag or leave ref empty."
  fi
elif [ -n "${REF:-}" ]; then
  sha=$(commit_of "$REF") || error "Ref '$REF' does not exist."
else
  sha="$DEFAULT_SHA"
fi

published=$(gh api --paginate "repos/$GITHUB_REPOSITORY/releases" \
  --jq ".[] | select(.tag_name == \"$TAG\" and (.draft | not)) | .id")
if [ -n "$published" ] && [ "${REPLACE:-false}" != true ]; then
  error "Release $TAG is already published. Use a new tag, or run again with 'replace' enabled."
fi

{
  echo "tag=$TAG"
  echo "sha=$sha"
  echo "prerelease=$prerelease"
} >> "$GITHUB_OUTPUT"
echo "Releasing $TAG from $sha (prerelease: $prerelease)"
