# Releasing

How the PICO9918 firmware and [pico9918-core](https://github.com/visrealm/pico9918-core) are
branched, fixed, versioned, tagged and released. What a major, minor or patch release may contain is
in [ROADMAP.md](ROADMAP.md); the build mechanics of a pre-release are in
[BUILDING.md](BUILDING.md#cutting-a-pre-release).

## Branches

| Branch | Holds |
|---|---|
| `main` | The latest final release. The default branch, and what a visitor to the repository sees. |
| `releases/vX.Y` | One per minor line still being worked on: its patch releases, or its pre-releases. |

Today that is `releases/v1.3` (patches to the released v1.3) and `releases/v2.0` (v2.0.0
pre-releases). A line's branch lives as long as the line gets releases; once it will not, delete it.
Its tags keep everything, and `git branch releases/vX.Y vX.Y.Z` brings it back if a patch is ever
needed after all.

Patches are tags on the line's branch, never branches of their own: there is no `releases/v1.3.1`.

Work too big for a commit or two goes on a short-lived topic branch off the line it targets, merged
back when it is done. Unfinished work can wait on the private mirror (`pico9918_priv`). A branch
worth keeping that will not be merged becomes an `archive/<name>` tag on the private mirror, not a
branch.

Rulesets on this repository and on pico9918-core hold this in place:

| Ref | Rule |
|---|---|
| `main` | Changes only by pull request, merged with a merge commit; no force-push, no deletion |
| `releases/**` | No deletion. Force-push is allowed, but a bad push is better undone with `git revert` |
| `v*` tags | Cannot be deleted or moved |

Squash and rebase merges are refused on `main` because they copy a line's commits instead of
merging them, and the next forward merge then conflicts. To delete a finished line, or for a real
emergency on `main`, set the ruleset to Disabled under Settings, Rules, and enable it again after.

## Changes that go straight to main

`main` is the oldest line. A change that is true of the released version and has to be live now -
the README, the docs, the web site and its workflow - goes to `main` by pull request, and `main` is
then merged into `releases/v1.3`, and that into `releases/v2.0`, straight away. Never the other way:
merging a line into `main` early would ship its unreleased fixes and its pre-release version.

Code fixes do not qualify, however small. They go on a line and ship in its next release.

## Fixing a bug

1. Fix it on the **oldest maintained line that has the bug**. A bug in v1.3 that v2.0 also has is
   fixed on `releases/v1.3`, even when it was found while working on v2.0.
2. Merge that line into every newer line: `releases/v1.3` into `releases/v2.0`.
3. Test on the board for each line the fix reaches.

A bug only a newer line has (anything V9938) is fixed on that line alone.

Always merge forward, never back, and never cherry-pick between lines. A newer line contains all of
every older one, so a forward merge is always right and a backward one never is: it would carry
v2.0 features into a v1.3 patch. A merge also leaves a record git can check -
`git branch --contains <fix>` - where a cherry-pick leaves an unrelated copy.

Merge after every fix, or at least before every release of the newer line. A small merge stays
trivial.

When a merge conflicts on the version lines (see below), keep the **newer** line's values. Each
line has its own version, and the merge never carries one across.

## Versions

A version is set in two places, which must agree:

- `CMakeLists.txt`: `PICO9918_MAJOR_VER`, `_MINOR_VER`, `_PATCH_VER` and `PICO9918_PRERELEASE`.
- `core/CMakeLists.txt`: the `project(pico9918_core VERSION X.Y.Z)` line and its own
  `PICO9918_PRERELEASE`.

`PICO9918_PRERELEASE` is the stage the branch is **heading for**: `alphaN`, `betaN` or `rcN`, or
empty only in the commit that is the final release. An untagged build reports it, so a test build
can never be mistaken for a release. Advance it as soon as a tag is pushed:

| Just released | The line moves to |
|---|---|
| `v2.0.0-alpha2` | `2.0.0`, `alpha3` (or `beta1` once the version is feature-complete) |
| `v2.0.0-beta1` | `2.0.0`, `beta2` |
| `v1.3.0` | `1.3.1`, `beta1` |

A patch line starts at `beta1`: patch builds are meant to be close to releasable. A new major or
minor starts at `alpha1`. The config layout freezes at a version's first pre-release - see
[BUILDING.md](BUILDING.md#cutting-a-pre-release).

## Cutting a pre-release

1. On the line's branch, with `PICO9918_PRERELEASE` already at the stage being cut, update
   `CHANGELOG.md`.
2. Tag the branch tip `vX.Y.Z-stageN` and push the tag. The **Release Build** workflow builds the
   firmware and configurators from it, and fails if the tag does not match `CMakeLists.txt`.
3. Create the GitHub release by hand from that tag, marked as a pre-release, with the run's
   artifacts attached.
4. Advance the stage (see Versions), commit, and push.

## Cutting a final release

1. On the line's branch, empty `PICO9918_PRERELEASE` in both files and date the version's
   `CHANGELOG.md` entry. Commit as `Release vX.Y.Z`.
2. Tag that commit `vX.Y.Z` and push the tag. The **Release Build** workflow builds it.
3. Create the GitHub release by hand from the tag, with the run's artifacts attached.
4. Open a pull request from the line's branch into `main` and merge it, so `main` is the release.
5. On the line's branch, move to the next patch at `beta1` (see Versions), commit, and push.
6. Merge the line into every newer line. Keep the newer line's version lines, and carry the new
   `CHANGELOG.md` entry across.

## Publishing pico9918-core

The library is developed in `core/` and published to its own repository with `core/tools/publish.sh`,
run from the firmware repository root. The published repository has the same branches as this one,
and the script builds on the one named by `-t`:

```
sh core/tools/publish.sh -t releases/v1.3 -m "Release v1.3.1"
git push https://github.com/visrealm/pico9918-core.git publish:releases/v1.3
```

It writes a local `publish` branch and stops; the push is a separate, deliberate step. Tag the
published commit with the firmware's version, pre-releases included, and for a final release open a
pull request from the line into the library's `main` and merge it, as for the firmware.

When a line is merged forward here, merge it forward in the library's repository too, so both keep
the same history shape. The merge takes the newer line's tree as it stands: the library is a copy
of `core/`, and the firmware merge has already settled what that is.
