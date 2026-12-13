# M0-01 Repository Root Cleanup List

| Field | Value |
|---|---|
| Task | M0-01 (COMPAT D10) |
| Date | 2026-12-13 |
| Status | Approved and executed 2026-12-13 (STATUS D-7) |
| Basis | `git status --ignored --porcelain` on `v2/M0` (branched from `main` at `5785e12`) |

No files have been deleted or moved yet. Every untracked or ignored item at the repository root
(114 entries total: 1 untracked, 113 ignored) is catalogued below for owner approval.

## Summary

| Category | Count | Recommendation |
|---|---|---|
| Active CMake build output (`build/`) | 1 | Keep in place (do not remove) |
| Legacy design reference PNGs | 3 | Move to `tools/snapshots/legacy/` |
| Pre-commit docs archive (`docs.zip`) | 1 | Delete (superseded by committed `docs/` in `5785e12`) |
| Duplicate asset PNGs and samples | 7 | Delete (`On/Off Button.png` are SHA-256 identical to tracked assets) |
| Debug crop and screenshot PNGs | 71 | Delete |
| Stale 2026-12-12 root `--snapshot` PNGs | 5 | Delete (`docs/proposals/ui-audit/offscreen/` holds v1.2 audit PNGs) |
| Stale `.obj` scratch binaries | 2 | Delete |
| JVM crash and replay logs (`hs_err_pid*`, `replay_pid*`) | 18 | Delete |
| Debug log and screenshot script | 2 | Delete |
| Local agent/IDE tooling folders and config | 4 | Owner choice: remove (needed if `git status --ignored` at root shows only `build/`) or keep |
| **Total** | **114** | |

---

## 1. Keep in place

| Path | Status | Type | Modified | Notes |
|---|---|---|---|---|
| `build/` | `!!` | directory | 2026-12-13 06:58:45 | Active CMake/Ninja Release build directory |

---

## 2. Recommended to move to `tools/snapshots/legacy/` (3 files)

Original high-resolution channel strip mockup, scaled reference, and JUCE-vs-reference comparison.

| File | Status | Dimensions | Size (bytes) | Modified | Notes |
|---|---|---|---|---|---|
| `base.png` | `!!` | 755x4010 | 870,421 | 2026-09-25 06:59:10 | Original high-resolution strip design mockup |
| `ref_channel_strip.png` | `!!` | 192x1024 | 171,126 | 2026-09-26 16:51:36 | Scaled design reference strip |
| `side_by_side_comparison.png` | `!!` | 400x1024 | 221,564 | 2026-09-26 17:02:58 | Reference vs JUCE strip comparison |

---

## 3. Recommended to delete: untracked archive (1 file)

| File | Status | Size (bytes) | Modified | Notes |
|---|---|---|---|---|
| `docs.zip` | `??` | 815,949 | 2026-12-12 22:06:38 | Pre-commit zip of `docs/` (contains ADR 0001-0009; `5785e12` already committed `docs/` including ADR 0010) |

---

## 4. Recommended to delete: duplicate assets and extraction samples (7 files)

| File | Status | Dimensions | Size (bytes) | Modified | Notes |
|---|---|---|---|---|---|
| `Off Button.png` | `!!` | 307x302 | 54,276 | 2026-09-26 05:14:37 | SHA-256 identical to tracked `OffButton.png` |
| `On Button.png` | `!!` | 307x302 | 56,229 | 2026-09-26 05:14:29 | SHA-256 identical to tracked `OnButton.png` |
| `button_dm.png` | `!!` | 270x120 | 19,336 | 2026-09-26 16:33:23 | Crop sample of DM button (tracked asset is `BtnDm.png`) |
| `button_vst.png` | `!!` | 270x120 | 20,274 | 2026-09-26 16:33:23 | Crop sample of VST button (tracked asset is `BtnVst.png`) |
| `gain_knob_sample.png` | `!!` | 300x300 | 37,043 | 2026-09-26 16:31:38 | Crop sample from `base.png` |
| `pan_knob_sample.png` | `!!` | 300x300 | 37,197 | 2026-09-26 16:31:38 | Crop sample from `base.png` |
| `vst_dm_sample.png` | `!!` | 320x370 | 48,491 | 2026-09-26 16:32:06 | Crop sample from `base.png` |

---

## 5. Recommended to delete: stale 2026-12-12 root snapshots (5 files)

Produced on 2026-12-12 21:22:07 before the fresh rebuild; `channel_strip_snapshot.png` is SHA-256
identical to `docs/proposals/ui-audit/offscreen/channel_strip_snapshot.png`, and the full v1.2
audit snapshots are already committed under `docs/proposals/ui-audit/`.

| File | Status | Dimensions | Size (bytes) | Modified |
|---|---|---|---|---|
| `channel_strip_snapshot.png` | `!!` | 118x640 | 31,170 | 2026-12-12 21:22:07 |
| `control_server_snapshot.png` | `!!` | 580x620 | 45,253 | 2026-12-12 21:22:07 |
| `dsd_mixer_snapshot.png` | `!!` | 1464x720 | 100,276 | 2026-12-12 21:22:07 |
| `output_bay_snapshot.png` | `!!` | 524x656 | 28,649 | 2026-12-12 21:22:07 |
| `routing_matrix_snapshot.png` | `!!` | 820x620 | 35,224 | 2026-12-12 21:22:07 |

---

## 6. Recommended to delete: debug crops and blank screenshots (71 files)

| File | Status | Dimensions | Size (bytes) | Modified |
|---|---|---|---|---|
| `box1.png` | `!!` | 755x125 | 60,345 | 2026-09-26 16:48:06 |
| `crop_buttons.png` | `!!` | 192x150 | 25,079 | 2026-09-26 17:10:40 |
| `crop_fader.png` | `!!` | 650x1500 | 120,711 | 2026-09-26 16:30:35 |
| `crop_fader_bottom.png` | `!!` | 192x160 | 6,059 | 2026-09-26 17:10:40 |
| `crop_fader_mid.png` | `!!` | 192x150 | 7,060 | 2026-09-26 17:10:40 |
| `crop_fader_top.png` | `!!` | 192x150 | 8,142 | 2026-09-26 17:10:40 |
| `crop_gain.png` | `!!` | 192x85 | 9,229 | 2026-09-26 17:10:40 |
| `crop_input.png` | `!!` | 192x55 | 10,431 | 2026-09-26 17:10:40 |
| `crop_oled.png` | `!!` | 192x150 | 33,057 | 2026-09-26 17:10:40 |
| `crop_onoff.png` | `!!` | 192x124 | 15,750 | 2026-09-26 17:10:40 |
| `crop_pan.png` | `!!` | 192x90 | 12,230 | 2026-09-26 17:10:40 |
| `crop_row1.png` | `!!` | 650x300 | 74,242 | 2026-09-26 16:30:35 |
| `crop_row2.png` | `!!` | 650x300 | 72,766 | 2026-09-26 16:30:35 |
| `current_screenshot.png` | `!!` | 1463x914 | 5,313 | 2026-09-26 16:50:49 |
| `dsd_mixer_screenshot.png` | `!!` | 1463x914 | 5,313 | 2026-09-26 16:59:26 |
| `fader_crop_scaled.png` | `!!` | 332x770 | 43,702 | 2026-09-26 16:44:26 |
| `fader_scale_left.png` | `!!` | 95x780 | 14,199 | 2026-09-26 16:50:09 |
| `fader_top_detail.png` | `!!` | 450x400 | 30,749 | 2026-09-26 16:45:35 |
| `fader_zone_crop.png` | `!!` | 192x397 | 17,633 | 2026-09-26 16:53:38 |
| `gain_crop.png` | `!!` | 664x450 | 106,328 | 2026-09-26 16:44:26 |
| `gain_knob_snap.png` | `!!` | 68x53 | 1,769 | 2026-09-26 17:11:53 |
| `gain_left.png` | `!!` | 350x450 | 60,501 | 2026-09-26 16:48:46 |
| `gain_pill.png` | `!!` | 314x140 | 20,751 | 2026-09-26 16:49:02 |
| `gain_ref_crop.png` | `!!` | 65x70 | 5,122 | 2026-09-26 17:08:16 |
| `gain_right.png` | `!!` | 314x450 | 46,524 | 2026-09-26 16:48:46 |
| `inspect_fader_scaled.png` | `!!` | 251x533 | 24,169 | 2026-09-26 16:43:57 |
| `inspect_gain.png` | `!!` | 755x470 | 124,436 | 2026-09-26 16:43:57 |
| `inspect_oled.png` | `!!` | 755x700 | 297,476 | 2026-09-26 16:43:57 |
| `inspect_onoff.png` | `!!` | 755x510 | 107,571 | 2026-09-26 16:43:57 |
| `inspect_pan.png` | `!!` | 755x350 | 89,514 | 2026-09-26 16:43:57 |
| `inspect_row1.png` | `!!` | 755x300 | 83,726 | 2026-09-26 16:43:57 |
| `inspect_row2.png` | `!!` | 755x350 | 85,508 | 2026-09-26 16:43:57 |
| `knob_32.png` | `!!` | 32x32 | 2,201 | 2026-09-26 17:12:31 |
| `knob_32_0.png` | `!!` | 32x32 | 2,201 | 2026-09-26 17:12:31 |
| `knob_32_57.png` | `!!` | 32x32 | 2,189 | 2026-09-26 17:12:31 |
| `knob_36.png` | `!!` | 36x36 | 2,645 | 2026-09-26 17:08:53 |
| `knob_bicubic.png` | `!!` | 32x32 | 1,914 | 2026-09-26 17:11:30 |
| `knob_bilinear.png` | `!!` | 32x32 | 1,995 | 2026-09-26 17:11:30 |
| `knob_full_rot_scaled.png` | `!!` | 32x32 | 2,218 | 2026-09-26 17:12:31 |
| `knob_lanczos.png` | `!!` | 32x32 | 2,201 | 2026-09-26 17:11:30 |
| `mute_button_crop.png` | `!!` | 170x150 | 17,025 | 2026-09-26 16:45:02 |
| `oled_crop.png` | `!!` | 664x628 | 273,031 | 2026-09-26 16:44:15 |
| `oled_crop_p1.png` | `!!` | 664x180 | 78,640 | 2026-09-26 16:47:22 |
| `oled_crop_p2.png` | `!!` | 664x180 | 78,762 | 2026-09-26 16:47:22 |
| `oled_crop_p3.png` | `!!` | 664x120 | 46,343 | 2026-09-26 16:47:22 |
| `oled_crop_p4.png` | `!!` | 664x148 | 71,020 | 2026-09-26 16:47:22 |
| `oled_lower.png` | `!!` | 664x160 | 64,146 | 2026-09-26 16:46:53 |
| `oled_meter.png` | `!!` | 664x148 | 71,020 | 2026-09-26 16:46:53 |
| `oled_mid.png` | `!!` | 664x170 | 71,415 | 2026-09-26 16:46:53 |
| `oled_top.png` | `!!` | 664x150 | 66,780 | 2026-09-26 16:46:53 |
| `onoff_crop.png` | `!!` | 664x510 | 104,862 | 2026-09-26 16:44:26 |
| `pan_crop.png` | `!!` | 664x270 | 71,737 | 2026-09-26 16:44:26 |
| `pan_knob_snap.png` | `!!` | 40x40 | 874 | 2026-09-26 17:04:45 |
| `pan_left.png` | `!!` | 350x270 | 33,612 | 2026-09-26 16:49:10 |
| `pan_right.png` | `!!` | 314x270 | 37,245 | 2026-09-26 16:49:10 |
| `pan_snap_crop.png` | `!!` | 55x60 | 1,537 | 2026-09-26 17:12:47 |
| `pfl_button_crop.png` | `!!` | 170x150 | 16,427 | 2026-09-26 16:45:02 |
| `preview_scaled.png` | `!!` | 188x1002 | 113,452 | 2026-09-26 16:43:37 |
| `row1_crop.png` | `!!` | 664x260 | 75,083 | 2026-09-26 16:44:26 |
| `row2_crop.png` | `!!` | 664x280 | 76,673 | 2026-09-26 16:44:26 |
| `screen_strip1.png` | `!!` | 150x630 | 447 | 2026-09-26 16:51:01 |
| `snap_fader.png` | `!!` | 118x240 | 4,963 | 2026-09-26 17:03:08 |
| `snap_gain_pan.png` | `!!` | 118x130 | 7,283 | 2026-09-26 17:03:08 |
| `snap_onoff.png` | `!!` | 118x90 | 6,472 | 2026-09-26 17:03:08 |
| `snap_rows.png` | `!!` | 118x100 | 3,096 | 2026-09-26 17:03:08 |
| `snap_top_oled.png` | `!!` | 118x120 | 4,930 | 2026-09-26 17:03:08 |
| `thumb_found.png` | `!!` | 360x350 | 30,673 | 2026-09-26 16:45:48 |
| `thumb_in_base.png` | `!!` | 250x1570 | 70,549 | 2026-09-26 16:45:27 |
| `top_800.png` | `!!` | 755x800 | 326,692 | 2026-09-26 16:47:53 |
| `top_header_crop.png` | `!!` | 755x120 | 28,186 | 2026-09-26 16:47:08 |
| `vst_dm_crop.png` | `!!` | 300x270 | 33,224 | 2026-09-26 16:45:02 |

---

## 7. Recommended to delete: `.obj`, JVM crash/replay logs, and debug scratch files (22 files)

| File | Status | Size (bytes) | Modified | Category |
|---|---|---|---|---|
| `audit_timing.obj` | `!!` | 786,168 | 2026-09-12 10:05:32 | Stale object file |
| `measure_latency.obj` | `!!` | 669,726 | 2026-09-12 09:57:11 | Stale object file |
| `hs_err_pid24020.log` | `!!` | 21,909 | 2026-09-24 22:14:30 | JVM crash log |
| `hs_err_pid24732.log` | `!!` | 52,668 | 2026-09-24 22:13:57 | JVM crash log |
| `hs_err_pid27256.log` | `!!` | 21,906 | 2026-09-24 22:14:30 | JVM crash log |
| `hs_err_pid31676.log` | `!!` | 52,488 | 2026-09-24 22:10:39 | JVM crash log |
| `hs_err_pid33236.log` | `!!` | 104,005 | 2026-09-24 20:05:11 | JVM crash log |
| `hs_err_pid35084.log` | `!!` | 77,198 | 2026-09-24 22:07:20 | JVM crash log |
| `hs_err_pid3524.log` | `!!` | 21,907 | 2026-09-24 22:14:30 | JVM crash log |
| `hs_err_pid41388.log` | `!!` | 51,313 | 2026-09-24 22:14:30 | JVM crash log |
| `hs_err_pid42040.log` | `!!` | 128,271 | 2026-09-24 22:07:52 | JVM crash log |
| `hs_err_pid43116.log` | `!!` | 361,667 | 2026-09-24 22:14:29 | JVM crash log |
| `hs_err_pid43516.log` | `!!` | 57,417 | 2026-09-24 22:07:24 | JVM crash log |
| `hs_err_pid46212.log` | `!!` | 75,994 | 2026-09-24 22:07:53 | JVM crash log |
| `replay_pid24732.log` | `!!` | 282,126 | 2026-09-24 22:13:57 | JVM compiler replay log |
| `replay_pid33236.log` | `!!` | 1,310,784 | 2026-09-24 20:05:11 | JVM compiler replay log |
| `replay_pid35084.log` | `!!` | 722,959 | 2026-09-24 22:07:20 | JVM compiler replay log |
| `replay_pid41388.log` | `!!` | 326,913 | 2026-09-24 22:14:30 | JVM compiler replay log |
| `replay_pid43516.log` | `!!` | 394,648 | 2026-09-24 22:07:24 | JVM compiler replay log |
| `replay_pid46212.log` | `!!` | 930,767 | 2026-09-24 22:07:53 | JVM compiler replay log |
| `debug_log.txt` | `!!` | 6,263 | 2026-12-12 21:22:18 | Snapshot debug log |
| `capture.ps1` | `!!` | 670 | 2026-09-26 16:59:11 | One-off screenshot capture script |

---

## 8. Owner decision needed: local agent/IDE tooling items at root (4 entries)

The M0-01 Accept criterion states: "`git status --ignored` at the root shows only build output."
The four entries below belong to local agent/extension configurations rather than build output:

| Entry | Status | Modified | Contents | Recommendation |
|---|---|---|---|---|
| `.claude/` | `!!` | 2026-11-17 21:01:59 | Registered git worktree `.claude/worktrees/mixer-console-analysis-541c9b` (branch `claude/mixer-console-analysis-541c9b`, clean working tree, same tree as `f8ddd5b` merged in PR #1 `67c1ee3`) | Remove via `git worktree remove` if no longer needed (or keep if still used; note `git status --ignored` will still list `.claude/` if kept) |
| `.github/` | `!!` | 2026-10-20 15:58:44 | `.github/modernize/java-upgrade/hooks/` with local `.gitignore` (`**/*`) | Delete (appears to be an unrelated extension leftover) |
| `.opencode/` | `!!` | 2026-11-25 05:44:46 | OpenCode `agents/`, `package.json`, `package-lock.json` | Delete if no longer using OpenCode here, or keep |
| `opencode.jsonc` | `!!` | 2026-10-01 14:03:21 | OpenCode local model config (`ollama/qwen3:8b`) | Delete if no longer using OpenCode here, or keep |

## 9. Approval request

Please confirm which option to apply for M0-01:
- **Option A (Recommended)**: Move `base.png`, `ref_channel_strip.png`, and `side_by_side_comparison.png` to `tools/snapshots/legacy/`; delete all 106 files in sections 3-7; remove `.claude/` (via `git worktree remove`) and delete `.github/`, `.opencode/`, `opencode.jsonc` so `git status --ignored` at the root shows only `build/`.
- **Option B**: Same file cleanup as Option A, but keep `.claude/`, `.opencode/`, `opencode.jsonc` (and/or `.github/`) untouched in place.
- **Option C**: Custom selection (specify any additional files to keep or leave untouched).
