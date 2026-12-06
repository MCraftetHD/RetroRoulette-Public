# Publishing without shipping ROMs

This repository is safe to publish **only after its history is clean**. The
working tree is clean now: `roms/` is git-ignored, and no cartridge image is
tracked. History is a different matter.

## What the ignore rule does and does not do

`.gitignore` stops new commits from adding a dump. It does **not** remove dumps
from commits that already exist. In this checkout:

- 23 older commits touch `ROMs/` or `Planned_ROMs/`;
- their history contains 384 ROM blobs (the pack is ~150 MiB);
- the GitHub remote is `https://github.com/MCraftetHD/retro-roulette.git`.

If the repository is made public with that history, every one of those images
can be downloaded from the commit history even though the current tree no
longer has them. Deleting the files in a new commit is not enough.

## Recommended: publish a fresh repository

For a first public release this is the simplest and safest route. It keeps the
full private history in the existing repository and publishes only the current,
clean tree:

```sh
# 0. Commit the current cleanup first (the tree and history steps below use HEAD).
git status   # expect no dump under roms/ as a tracked file

# 1. Back up the current repository, including all branches and tags.
git bundle create ../retro-roulette-full-backup.bundle --all

# 2. Export the current working tree (no .git, no ignored files).
git archive --format=tar HEAD -o ../retro-roulette-tree.tar
#    roms/ is ignored, so it is not in the archive; check before uploading:
tar -tf ../retro-roulette-tree.tar | grep -Ei '\.(nes|sfc|smc|gb|gbc|md)$' || echo "clean"

# 3. Create a new empty GitHub repository, then publish that tree as its first
#    commit (this is a *new* history, so nothing older can leak).
mkdir ../retro-roulette-public && tar -xf ../retro-roulette-tree.tar -C ../retro-roulette-public
cd ../retro-roulette-public
git init -b main
git add .
git commit -m "Retro Roulette 0.24.0"
git remote add origin https://github.com/MCraftetHD/<new-repo>.git
git push -u origin main
```

Then copy in the submodule pins (a `git archive` does not include submodule
contents): `git submodule add` each pinned engine, or commit the same gitlinks
from the private checkout (`git read-tree`/`git update-index --cacheinfo`).

## Alternative: rewrite the existing history

Only if the existing repository, issues, and PR references must be preserved.
Install [`git-filter-repo`](https://github.com/newren/git-filter-repo) and work
on a mirror clone, never on the only copy:

```sh
git clone --mirror https://github.com/MCraftetHD/retro-roulette.git rr-clean.git
cd rr-clean.git
git filter-repo \
  --path ROMs --path Planned_ROMs --path roms \
  --invert-paths
```

That also removes the current `roms/README.md` (it lived under `roms/`), which
is correct for the old commits but not for `HEAD`. Restore it from the backup
bundle and commit it again, together with `.gitignore` and the path updates in
the docs and tests.

Also strip dumps that were committed outside those directories:

```sh
git filter-repo --path-glob '*.nes'  --invert-paths
git filter-repo --path-glob '*.sfc'  --invert-paths
git filter-repo --path-glob '*.smc'  --invert-paths
git filter-repo --path-glob '*.gb'   --invert-paths
git filter-repo --path-glob '*.gbc'  --invert-paths
git filter-repo --path-glob '*.md'   --invert-paths  # only if no Markdown is needed
```

`--path-glob '*.md'` would delete documentation too; prefer listing the Genesis
dump paths individually. After rewriting:

```sh
git count-objects -vH
git log --all --name-only --pretty=format: | grep -Ei '\.(nes|sfc|smc|gb|gbc|md)$' | sort -u
```

The second command must print nothing before you force-push:

```sh
git push --force --all
git push --force --tags
```

Caveats: forks and clones keep their own copies, GitHub may keep unreachable
objects for a while, and pull requests that reference old commits can still
show them. If the repository was ever public, the only reliable purge is a new
repository (or asking GitHub Support to run a garbage collection on it).

## Before the first public push

- [ ] `git status --ignored` shows `roms/` as ignored, not tracked.
- [ ] `git ls-files | grep -Ei '\.(nes|sfc|smc|gb|gbc|md)$'` prints nothing.
- [ ] `git log --all --name-only` contains no cartridge path (or the new repo
      has a single fresh commit).
- [ ] `Archiv.zip`, `buildrun.txt`, `release/`, `build*/` and `dist*/` are not
      part of the published tree.
- [ ] A source ZIP built from the tag contains `roms/README.md` only.
- [ ] `docs/ROM_CATALOG.md` documents fingerprints, not files.
- [ ] A license is present if you want others to reuse the code. There is no
      `LICENSE` file in this checkout today.
