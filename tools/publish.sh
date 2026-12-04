#!/usr/bin/env bash
# Push main to GitLab (origin), the forge and GitHub; with a version, also tag it and publish the
# release on all three. The in-game updater and the launcher read the forge's latest release, and
# install its BlacklistRecomp-Setup-<version>.exe asset.
#
#   tools/publish.sh                      # push main to origin + forge + github
#   tools/publish.sh 0.1.0 notes.md       # also tag v0.1.0 and release it with
#                                         #   dist/BlacklistRecomp-Setup-0.1.0.exe        (installer + launcher)
#                                         #   dist/BlacklistRecomp-0.1.0-Windows-x64.zip  (RecompLauncher)
#
# Build the release first: tools\build_release.bat (VERSION must be the version given here).
# Needs: glab (GitLab), tea logged in as "forge" (git.8gramlabs.com), gh (GitHub).
# Never force-pushes: a rejected push stops the script.
set -euo pipefail
cd "$(dirname "$0")/.."

GLAB="${GLAB:-$LOCALAPPDATA/Programs/glab/glab}"
TEA="${TEA:-$LOCALAPPDATA/Microsoft/WinGet/Packages/Gitea.tea_Microsoft.Winget.Source_8wekyb3d8bbwe/tea.exe}"
GL_REPO="octagram-labs-group/Project-Blacklist-360"
FJ_REPO="8gramlabs/Project-Blacklist-360"
GH_REPO="760hdz-creator/Project-Blacklist-360"

for r in origin forge github; do git push "$r" main:main; done

VERSION="${1:-}"
[ -z "$VERSION" ] && { echo "pushed main to origin, forge and github"; exit 0; }
NOTES="${2:?notes file (markdown) required with a version}"
TAG="v$VERSION"
EXE="dist/BlacklistRecomp-Setup-$VERSION.exe"
RLZIP="dist/BlacklistRecomp-$VERSION-Windows-x64.zip"

[ "$(tr -d '\r\n' < VERSION)" = "$VERSION" ] || { echo "VERSION file is not $VERSION"; exit 1; }
[ "$(head -c2 "$EXE")" = "MZ" ] || { echo "$EXE missing: run tools\build_release.bat"; exit 1; }
[ -f "$RLZIP" ] || { echo "$RLZIP missing: run tools\build_release.bat"; exit 1; }
[ "$EXE" -nt runtime/build/blacklist.exe ] || { echo "$EXE is older than blacklist.exe: rebuild with tools\build_release.bat"; exit 1; }

git tag -a "$TAG" -m "Blacklist Recomp $VERSION" 2>/dev/null || echo "tag $TAG exists, reusing it"
for r in origin forge github; do git push "$r" "refs/tags/$TAG"; done

# The forge first: it is the update feed.
"$TEA" release create --login forge --repo "$FJ_REPO" --tag "$TAG" --title "Blacklist Recomp $VERSION" \
    --note "$(cat "$NOTES")" --asset "$EXE" --asset "$RLZIP"
"$GLAB" release create "$TAG" "$EXE" "$RLZIP" --name "Blacklist Recomp $VERSION" --notes-file "$NOTES" -R "$GL_REPO"
gh release create "$TAG" "$EXE" "$RLZIP" --title "Blacklist Recomp $VERSION" --notes-file "$NOTES" -R "$GH_REPO"

echo "released $TAG on the forge, GitLab and GitHub"
