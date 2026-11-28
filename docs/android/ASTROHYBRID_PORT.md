# AstroHybrid engine patches: what was ported and what was not

_2026-11-28._ Source: github.com/imnotsharingmyname/pcportastrobot (AstroHybrid), engine patches in
`Source/kyty-hybrid`, `Source/hybrid/patches`, `Source/experiments/KYTY_*` and their merged/open PRs
(#313-#326, #327, #359, #368, #370). Their base is **not upstream KytyPS5**: it is `u59-windows-20261024-int21`
(a Biggsy/Jetsku integration branch) plus patches.

## The key finding

Almost every CP/front-end win in AstroHybrid targets subsystems that exist neither in upstream `main` nor in
this fork: `DrawRun`, `SyncEpoch`, the CP recorder / barrier batcher, `drawPrep` workers + `bindingPlan`,
`TextureBindingMemo`, `DescriptorSetReuse`, the `hangWatchdog` event table, deferred-unprotect `PageManager`
(`ApplySpan`/`host_lock`), `VramBudget` pools and the eager-readback learner. Our front-end (walk workers,
record/submit pipe thread, SRT memo, `textureDescMemo`, `bindMemo`) is a different design, so those patches
have nothing to apply to. In particular the "deferred EOP label -> service command breaks DrawRun and advances
SyncEpoch" problem does not exist here: `WriteAtEndOfPipe` (graphicsRun.cpp) writes the label with a plain
memcpy on the GPU thread, and our `ProcessWatchdog` is already atomics-only.

## Ported

| Ours | Their patch / PR |
|---|---|
| 070ab364 (upstream 7eded28c) | kyty-hybrid/0091 (PR #368) descriptor allocation recovery |
| descriptor heap last-batch cache | kyty-hybrid/0082 (PR #322) |
| stream reservation alignment | kyty-hybrid/0083 (PR #323) |
| avplayer stable A/V clock | kyty-hybrid/0038 |

## Needs prerequisites (not ported)

0001/0002 (OPT_1/OPT_2: texture memo size, `ApplySpan` host_lock skip), 0011/0084/0076/0078/0086/0088
(draw-prep workers), 0014/0015 (CP diagnostics), 0024/0025 (commit-epoch fast path, SyncEpoch),
0073 (`VramBudget`), 0075 (`TextureBindingMemo`), 0077 (`RangeSignature`; our tracker has no such query),
0079/0081 (`DescriptorSetReuse`, shader-upload reuse), 0080 (binding prefetch), 0043/0048/0053/0058/0061/0065
(VRAM fallback chain over their `vma.cpp`), PR #327 (eager write readback, int22 learner).
PR #314/#325 (GC heap allocations) only matter above the memory-trigger threshold in our caches, so they were
left out. PR #370 (budget-first image allocation) was left out: our `CreateImage` has no recovery chain and a
unified-memory budget is soft, so it would add failures without a gain.

## Already in the tree / not applicable

PRT tiler RADV select (0092, already branch-based), `image_view_min_lod` optional (ours is an optional
feature), `uniformBufferStandardLayout` in spirv-val (no such validator call here), persistent cache title
override and pipeline-list tweaks (0016/0057: hybrid has no loader metadata), watchdog fast events (0012).
Everything DLSS/FSR/XeSS/framegen/controller/overlay/launcher/AnyPS5-bridge/Windows is skipped.
