# Syncing with xess-xmx-linux

xmxer is a cut-down copy of [xess-xmx-linux](https://github.com/HHHHanasak1/xess-xmx-linux). The file `UPSTREAM`
holds the upstream commit it last synced with.

## How to sync

Start from a clean tree, on a new branch so it's easy to throw away:

```sh
git switch -c sync
tools/sync-upstream.sh
```

The script lists the new upstream commits and applies their changes to the files xmxer has. New files under
`layer/src/`, `shim/src/` and `common/` come along too. Everything else upstream (the patched Mesa driver, their
installer and Proton hook) is skipped and listed.

To sync to a release instead of the latest commit:

```sh
tools/sync-upstream.sh v1.3.2
```

Only move forward. Don't pass something older than the commit in `UPSTREAM`.

## Conflicts

A conflict means upstream and xmxer changed the same lines. `git status` shows the files. Open each one, look for
`<<<<<<<`, keep what's right, then:

```sh
git add <file>
```

The places where xmxer differs most, so look there first:

- `layer/src/layer.c`: the pass-through for non-D3D12 apps, heaps being on by default, the XMX usage reports
- `layer/src/shim.c`: xmxer's own, upstream doesn't have it
- `shim/src/dll/D3D12Api.cpp`: the frame generation tag

To give up, run `git reset --hard` and delete the branch.

## Check it

```sh
make all shim controllib
make test test-layer
```

If upstream added a `.c` file in `layer/src/`, add it to `layer/build.sh` or the build fails at link time.

Then play a game and check `xmxer logs`. The tests can't tell you that XeSS still works on your GPU.

```sh
git commit -m "sync: xess-xmx-linux <commit>"
git switch main
git merge sync
git push
```

Read the script's list of skipped files now and then. A fix in upstream's installer or hook might be worth doing
by hand here.
