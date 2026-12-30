# AirBandScan roadmap

Status of this document: working plan, updated as the work goes. Dates are not promised; the order is.
Work happens on `feature/freq-lists-review` (PR #1 in the fork stays open until the owner decides; squash merge is the recommended way).
The sandbox branch `feature/test-develop-gt` is never touched.

Legend: **done** (in the branch, tested), **next** (agreed or obviously needed), **candidate** (an idea, not agreed, may change or be dropped),
**blocked** (waits for data or a decision).

## 0. Principles that every item must keep

1. The scanner is a 24/7 recorder first. New features are **optional, off by default** and must not interfere with scanning, recording or the API.
2. No hard ONNX / Python / YOLO dependency in the C++ program. Models run in a separate worker process, if at all. No new dependencies without a reason.
3. Digital signals are only detected and classified, never decoded here. HF digital dataset collection is done in URH.
4. Privacy: voice and doubtful IQ is never written to disk and never sent out. Only confirmed non-voice samples (and operator-declared non-voice ranges) can enter a dataset.
5. The web UI has no password: the port must not be exposed. Secrets never go on command lines; the API masks them.
6. A human decides what is voice. Automatic ignoring of wide areas is opt-in. Keep protects recordings; WAV is removed only for voice that has an MP3.
7. The existing IQ recording mechanism is not rewritten.

## 1. Done

| Area | What is in the branch |
|---|---|
| Lists and review | CSV lists with rules (auto / voice / ignore), scan modes search / lists / new, To review queue, per-receiver `active_lists`, bulk actions |
| Anti-jam | Gain guard, steady-signal quarantine, wideband zones (opt-in), skirts, **phase 1**: early release of quiet pauses, level decay, zone states (ACTIVE / PAUSED / CLEARED / WATCH / NORMAL) in the UI, API and Hub telemetry |
| Flood protection | Repeat rule for pulsed interference (`quarantine_repeat_count`), caps for Spectrum & undecoded (`max_other_count`, `max_other_gb`), band filter adopted only with pitch evidence |
| Ignore rule | Ignore entries now apply on every receiver, also when its `active_lists` does not include the list |
| Monitoring | `/metrics` incl. jam level, gain level, clipping, overloads, quarantined frequencies, learned noise floor per receiver; Hub registration, telemetry and heartbeat |
| Dataset (stages 1-5) | Specification v1, capture module (off by default), signal type and confirmation in To review, manual SigMF + manifest export, shape metadata and suggested box, capture limits, bulk labelling with an overwrite option |
| Review UI | Keyboard work on Spectrum & undecoded (J/K, Space, S, I, Shift+I, D, 1-5), undo for ignore and delete |

## 2. Next (in this order)

1. **Field check of the flood fix.** Run a day with `quarantine_repeat_count = 6`, `quarantine_repeat_window_min = 10`, `max_other_count = 3000`,
   `max_other_gb = 2`, `quarantine_release_quiet_min = 15`, `quarantine_level_decay_min = 60`. Look at: recordings per hour by class, size of Spectrum & undecoded,
   number of paused frequencies, any voice call lost on a paused frequency. Adjust the recommended values in the README from what is seen.
2. **Check the Ignore fix on 127.200 MHz** (receiver `main`). If it still records, collect the receiver's `active_lists`, the line in `interference.csv` and `/api/antijam`.
3. **RSP1 vs RTL-SDR sensitivity gap** (about 9.5 dB lower peak-over-noise on the RSP1 on a shared antenna). Decisive test: 50 ohm load on the input, scanner
   restarted, read `airbandscan_noise_floor_dbfs` for the RSP1 and for an RTL receiver, then with the antenna. If the RSP1 is not noise-limited by its own input,
   compare the RSP1 and RTL processing paths in the code (decimation, filters, level calibration).
4. **Dataset follow-ups.** Analyse the next export (integrity, labels against spectra, share of uncertain boxes); relabel the 12 clips found wrong
   (comb interference, spur carrier, unknown signal); optional "IQ clip" badge on review cards.
5. **Hub.** Confirm that the Hub accepts `interference.zones`; keep the rule that a Hub that is down changes nothing locally.

## 3. Candidates (not agreed yet)

* **Bulk "Not voice" for toneless review items** (no pitch, no speech activity), with a preview and Undo, to clear a backlog of noise in To review in one step.
* **Quarantine that survives a restart.** Today pauses live in memory only and a settings save restarts the scanner. A small state file would keep long pauses.
* **Noise floor relearned periodically** (it is learned once at start), so a slow change of the environment does not need a restart.
* **Flood alarm.** A metric and optional Telegram message when recordings per hour of one class jump far above the day average or the disk fills.
* **Per-frequency summary page** for interference: how often, which class, since when, whether paused, with one-click Ignore / Keep / Voice.
* **Settings changes without a scanner restart** for the keys that are read live (thresholds, quarantine keys).
* **Anti-jam phases beyond phase 1**, only as local-first logic with the Hub as an observer or an optional hint.
* **Range-specific profiles** (for example separate quarantine strictness for the airband and for the HF part) if one global setting proves too coarse.

## 4. Blocked until real data exists

* **Python YOLO worker** (separate process, suggestions only). Waits for enough confirmed clips per class (the registry rule: at least 30 confirmed samples from at least 3 sources before a class gets an ID).
* **URH importer** and final **VHF dataset profiles**: no numbers are fixed before real clips are analysed.
* **Optional dataset service and active learning** (stage 7 of `docs/DATASET_SPEC.md`).

## 5. Not planned

* Decoding of digital protocols inside the scanner (DMR, ACARS, VDL2, HF modes): classification only.
* Sending voice or doubtful audio or IQ to any external service.
* A password or user system in the web UI: the answer is a reverse proxy or a closed network.
* Automatic deletion of anything marked Keep or labelled by a human.

## 6. How the plan is run

* One topic per commit, tests with the feature, README updated in the same commit.
* After each stage: build everything, run the existing tests (`antijam_test` and `hop_test` take minutes), compare scanner behaviour with the feature off, no regression on RTL-SDR or other sources.
* Update on the machine: `cd ~/AirBandScan && git pull --ff-only && ninja -C build`.
* Open questions and measurements go to the section "Next" first; an item moves to "Done" only when it is tested and pushed.
