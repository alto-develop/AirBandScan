# Dataset capture and signal-class registry: specification v1 (draft)

Status: **specification only, no behaviour of the scanner changes.** Dataset capture is a separate, optional,
default-off module; it never blocks or alters scanning, demodulation, VAD, classification, recording or the API.
Work happens in `feature/freq-lists-review` (the sandbox branch `feature/test-develop-gt` is not touched).

## 1. Scope and principles

1. AirBandScan stays a full VHF/HF scanner; dataset capture is an add-on branch of the IQ stream.
2. YOLO is an assistant: `candidate -> YOLO suggestion -> To review -> human confirmation`. YOLO never changes
   voice / ignore / keep decisions and never silences a frequency.
3. Only **confirmed non-voice** samples enter a dataset. Voice and doubtful recordings never reach the disk as IQ,
   not even temporarily, and are never sent to any server.
4. No mandatory Python / YOLO / ONNX dependency in the C++ scanner. Models run in a separate worker process.
5. Class (what the spectrum looks like) and source (what produces it) are different things: the source is metadata.

## 2. Class registry

One global registry shared with URH Dataset Studio (`class_registry.json`, validated by `class_registry.py`).
Rules: IDs are never changed or reused (also not deprecated ones); new classes are appended; no reserved IDs.

Current registry (URH, `registry_version` 1.0.0):

| ID | name | status |
|---|---|---|
| 0-11 | wefax, cw, usb, lsb, am, nfm, psk, ft8, cis12, cis36, cis112, stanag | active |
| 12 | mixed (a confirmed, inseparable group; two separable transmissions get two boxes) | experimental |

Candidates live in `class_proposals.json` **without an ID**: definition, description, counters of confirmed samples.
A class gets the next free ID only after manual approval and at least **30 confirmed samples from at least 3
independent sessions**, without obvious duplicates. This is the threshold for an ID, not a promise of a sufficient
training set (hundreds to thousands per class are needed).

### 2.1 Noise / Interference candidates (spectral type only)

| candidate | meaning |
|---|---|
| `carrier` | a lone carrier confirmed as a foreign signal (not a target) |
| `narrowband_interference` | narrow-band foreign activity |
| `broadband_interference` | wide-band interference |
| `comb_interference` | comb of lines (spur comb) |
| `periodic_interference` | periodic pulses / structures |
| `broadcast_signal` | foreign broadcasting (also the sound carrier of analogue TV) |
| `intermodulation` | intermodulation products |
| `unknown_interference` | confirmed interference of undetermined type; dropped as a class if it proves to have no stable features |

Not classes: `noise` (a negative is an empty YOLO TXT), `weak_signal` (a reception property), `unknown_signal`
(an identification state), `overlapping_signals` (separable transmissions get separate boxes; `mixed` only for an
inseparable group).

### 2.2 VHF protocol candidates (non-voice only)

`acars`, `vdl2` (digital data). `dmr`, `dpmr`, `nxdn` only for confirmed service/data transmissions (beacons,
control channels), never conversation content; the plain VAD does not prove a digital frame has no voice, so such
samples need a transmission-type check before they can be confirmed. ATIS / VOLMET are **not classes**: they are
voice and stay as `service_type` metadata (see 3).

## 3. Metadata (`manifest.jsonl`, one JSON object per sample)

Required fields (draft; frequencies describe the real observation window, not only the nominal frequency):

```json
{
  "sample_id": "sha256 of the IQ file",
  "spec_version": "1",
  "source_system": "AirBandScan",
  "sensor_id": "abs_main", "receiver": "main", "hardware_profile": "rtlsdr",
  "antenna": "...", "filter": "...", "site": "site01 (coarse, no coordinates)",
  "session_id": "...", "capture_timestamp": "2026-12-24T09:00:00Z",
  "capture_profile": "VHF_25K",
  "sdr_center_hz": 125000000, "sdr_sample_rate_hz": 2400000, "gain_db": 38.6, "converter_hz": 0,
  "iq_file": "iq/<sample_id>.sigmf-data", "iq_sample_rate_hz": 25600, "iq_center_hz": 125002500,
  "decimation": {"method": "...", "from_hz": 2400000, "to_hz": 25600},
  "observation_window_hz": [124990000, 125015000],
  "nominal_frequency_hz": 125000000, "observation_offset_hz": 2500,
  "scanner": {"mode": "lists", "rule": "auto", "modulation": "am", "snr_db": 0.0, "jam_db": 0.0,
              "overload": false, "classifier_reason": "...", "user_decision": "none"},
  "annotation": {"state": "confirmed", "boxes": [{"global_class_id": 15, "class_name": "comb_interference"}]},
  "signal_family": "interference", "service_type": null, "protocol": null,
  "interference_type": "comb",
  "source": "unknown", "source_confirmed": false, "operator_comment": ""
}
```

* `annotation.state`: `unlabeled | suggested | confirmed | rejected`. Only `confirmed` is used for training.
* `source` values: `usb_device, hdmi_device, switching_power_supply, fm_transmitter, other_radio_station, unknown, other`.
  An unknown source does not prevent confirming the spectral class.
* `service_type` examples: `ATIS`, `VOLMET`, `analog_tv_audio`; `signal_family`: `voice | data | interference | ...`.
* One image may carry several boxes, each with its own global class. A negative is an empty TXT, not a class.

## 4. Training profiles and ID mapping

A model profile (`dataset_profiles.json`): `profile_id`, `name`, `description`, `selected_global_class_ids`,
`geometry_profile`, `dataset_filter`, `annotation_policy`, `train_config`. Profiles planned: `wefax_only`,
`signal_hf`, `signal_vhf`, `noise_interference`, `universal`, `custom`. On export, **local YOLO IDs are generated from the
profile** (local 0 is whatever the profile lists first), and the mapping is stored with the model in `model_registry.json`.

Rules: split train/val/test by session or transmission, never by random frames; a frozen golden test set; `RWM` stays
diagnostic material outside normal train/val; doubtful samples stay in Review/Quarantine; the random window shift is a
view augmentation, it does not change the IQ.

## 5. Geometry profiles

Not mixed without normalisation. Draft names: `HF_12K8` (current URH: 12.8 kHz, +-5 kHz window), `VHF_25K`,
`VHF_12K5`, `VHF_8K33`. Each fixes: sample rate, FFT size, hop, window width and centre, colour scale, PNG resolution,
axis orientation, YOLO coordinate rules. **The VHF parameters are not defined yet** (see audit, section 7).

## 6. Capture architecture (default off)

```
SDR -> scanner raw IQ block (shared_ptr)
        +-- existing Scanner / Channel (unchanged)
        +-- optional Dataset Capture listener (no copy in the scan thread)
              candidate gate: classified "not voice" with reliable evidence, else nothing is kept
              bounded queue -> background worker (decimate to the capture profile, write SigMF)
              -> quarantine -> human confirmation -> dataset
```

* The listener takes a reference to the already shared IQ block; decimation and file writing run in the worker.
  A full queue or an unavailable disk means the candidate is skipped and a diagnostic is logged; the scanner never waits.
* Decision sources: voice and doubtful never enter; "not voice" must come from reliable evidence (VAD without speech
  plus the classifier reason, not a single VAD miss); uncertain cases keep nothing.
* **Operator-declared non-voice ranges (the one exception).** The operator may mark a frequency range as a "known
  non-voice broadcast source" (e.g. the sound carrier of analogue TV, `service_type = analog_tv_audio`,
  class candidate `broadcast_signal`). For such a range, IQ candidates may enter the quarantine even when the classifier is
  unsure (programme audio can look like speech), because the human decided "not voice" in advance for the whole range, not
  the automation. Rules: opt-in per range (planned key `dataset_nonvoice_ranges`, empty by default), only the ranges the
  operator lists, still capped by the same TTL/quota, samples keep `source_confirmed = false` until reviewed, and the
  range must not contain channels used for air traffic voice. It is independent of `ignored` (a range can be both
  ignored for recording and used for capture, which needs the listener to see it; to be settled in the capture module).
* Default candidates stay as decided: only recordings classified "not voice" (steady / tone / data, no speech), such as the
  repeated 133.4917 MHz cards; doubtful and voice never enter outside the operator-declared ranges.
* Quarantine: separate directory, **TTL 7 days, 1 GB** (oldest unconfirmed candidates are removed first); confirmed
  samples move to the dataset and are not subject to TTL/quota. Voice-confirmed or rejected candidates are deleted at once.
* Consequence for the first version: a recording that is only later declared "not voice" in To review can be exported
  only if its IQ was captured while it was a candidate.
* Planned config keys (all per receiver unless noted, off by default): `dataset_capture`, `dataset_capture_profile`,
  `dataset_clip_s` (3-5), `dataset_quarantine_gb` (1), `dataset_quarantine_days` (7), `dataset_dir`.
* Storage (local, no server): `dataset/{iq,metadata,manifests,exports,quarantine,config}`; export is a manual ZIP
  (SigMF + manifest + YOLO labels produced with the URH DSP so training and inference share one pipeline).

## 7. Audit notes

**AirBandScan (checked in the code):**
* The pre-roll ring (`ring_`) holds **full-rate raw IQ** (the SDR sample rate, 2.4 MS/s by default) but only
  `preroll_ms + 100 ms` (default 300 + 100 ms). It is a pre-roll, not a capture buffer: a 3-5 s clip at 2.4 MS/s would be
  ~100 MB of cf32, so capture must decimate on the fly in the worker from the shared blocks that active channels already
  receive, instead of keeping raw IQ.
* The receiver sits on one scan window for `dwell_ms` (500 ms) when idle; capture is possible while a channel is active.
  The usable bandwidth is the SDR window (not the 16 kHz channel), which is enough for wide structures but only within
  the current window.
* **Prototype measured** (`dataset_bench = 1`, `iq_tap_test`, sandbox x86 core): decimating 2.4 MS/s to 32 kHz costs about
  **3-4 % of one core**, slowest block 0.6 ms, 0 dropped, ~30x real-time headroom; with a stuck worker `offer()` stays
  at ~0.001 ms and blocks are dropped and counted. `GET /api/dataset` and a log line every minute report it per receiver.
  The prototype decimates every block (the worst case); real capture would run only while a candidate is active.
* Not yet verified: the same cost on the i3-6100 with several receivers (run with `dataset_bench = 1` and read
  `/api/dataset`), and the exact set of capture
  profiles. These need a prototype measurement before the geometry parameters are fixed.

**URH Dataset Studio v1 registry zip (checked):** `class_registry.json/.py` exist (IDs 0-12, `mixed` experimental);
`profiles.py` takes class IDs from the registry; `train_and_validate_yolo.py` uses `ACTIVE_CLASS_NAMES`.
Still missing: dataset/model profiles with a global-to-local mapping (training writes `data.yaml` from the active list
index, which equals the global ID only while the active IDs are contiguous from 0, so it breaks as soon as a class is
added or deprecated), `class_proposals.json`, a split by session (the training script shuffles frames randomly with a
fixed 80/20), multi-box handling review, and the geometry profiles.

## 7a. Signal type and confirmation (stage 4, implemented)

In **Not decoded** and **To review** every card has a *Signal type* list (`GET /api/signal_types`: signal families,
interference kinds, `plain_noise` as a negative sample, `unknown_signal`), an optional *source* and a **Confirm** button
(`POST /api/rec/<id>/type?t=<type>&st=confirmed|rejected&src=<source>&note=<text>`, `t=` clears).

* Stored in the recording `.meta` (`sig_type`, `sig_state`, `sig_source`, `sig_note`) and, if an IQ clip exists, in its
  SigMF meta (`abs:annotation_state`, `abs:signal_type`, `abs:source`, `abs:source_confirmed`, `abs:operator_comment`).
* Never changes voice, ignore, keep or frequency rules, and a type is refused for voice recordings (privacy).
* A confirmed or rejected clip is no longer subject to the quarantine TTL/quota; only a person can remove it.
* Type names are stable ids; global YOLO class IDs stay in the URH class registry and are mapped at export (stage 5).

## 7b. Manual export (stage 5, implemented)

*Not decoded* has an **Export dataset** button (`POST /api/dataset/export`, download from `/dataset/export/<name>.zip`;
the last three exports are kept in `<dataset_dir>/export/`). The ZIP (stored, no compression) holds only clips whose
type a person **confirmed**: `iq/<sample_id>.sigmf-data` + `.sigmf-meta`, `manifest.json`, `manifest.csv`, `README.txt`.
Unlabeled and rejected clips are skipped. 

* `global_class_id` comes from the URH registry `urh_rf_classes 1.0.0` (ids 0-11: wefax, cw, usb, lsb, am, nfm, psk, ft8,
  cis12, cis36, cis112, stanag); other types (interference, other digital, noise) are `null` until the registry assigns ids.
* No YOLO boxes: a person confirmed the class of the clip, not a frequency box. Spectrogram images and labels are made on
  the URH side from the SigMF files (geometry profile, section 5); VHF geometry parameters are still open.
* Limits: no ZIP64, so up to ~3.5 GB and 65000 entries per export.

## 7c. Shape metadata and suggested box (implemented)

Each clip's SigMF meta carries what was measured **for that transmission** (the Channel keeps its own copy from the
scanner frame that opened it, so later hops do not change it):

* `abs:window_center_hz`, `abs:window_width_hz` (= `dataset_window_khz`, default 25, 10-150), `abs:iq_sample_rate_hz`.
  Output rate is 1.28 x the window, rounded to a smooth decimation of the SDR rate (25 kHz -> 32 kHz at 2.4 MS/s; 60 kHz -> 80 kHz).
  `dataset_test` measures the window: flat inside, **-6 dB at the nominal edge**, > 70 dB rejection beyond 0.85 x the width.
* `abs:shape_measured_at = scanner_open_frame`, `abs:bw6_hz`, `abs:bw15_hz` (null if unmeasured: the scanner measures only when the
  peak on the opening frame is >= 8 dB above the noise, bins <= 4 kHz).
* `abs:touches_window_edge` (measured box + one-bin margin reaches the capture window edge, or the -6 dB region reached the
  scanner window edge), `abs:box_uncertain` and `abs:box_uncertain_reason`
  (`not_measured | touches_capture_window_edge | touches_scanner_window_edge`).
* **Primary measurement is made on the clip itself** (`abs:measured_from = clip_psd`): Welch spectrum of the whole clip, the extent of all
  frequencies >= 6 dB above the noise floor (median of the usable part of the window, 0.45 x width), `abs:occupied_bw_hz`,
  `abs:occupied_peak_over_floor_db`. The first real export (28 clips) showed that the opening-frame measurement below was
  `not_measured` for every weak interferer (peak 6-8 dB at open, the scanner needs >= 8), so it is only a fallback now. A band
  that reaches within 12% of the window width of the edge counts as cut by the window (`touches_capture_window_edge`): this
  catches the 1 kHz combs that fill the whole 25 kHz window. A spectrum averaged over the whole clip is widened by short
  broadband clicks, and a wandering carrier smears below the threshold (`occupied_reason = not_above_noise`): both stay uncertain
  or get a person's correction.
* A SigMF annotation with **absolute** `core:freq_lower_edge`/`core:freq_upper_edge` (Hz) and the whole clip in time
  (`core:sample_start 0`, `core:sample_count`), `abs:box_source = scanner_bw6`, `abs:box_confirmed = false`, the raw measured
  edges and the margin (one scanner bin). It is only a suggestion for annotation, never ground truth. **No annotation is
  written when the box is uncertain.** Normalised YOLO coordinates are not stored: they depend on the future geometry profile.
* Old clips without these fields still load, annotate and export (`box_uncertain` reads as true).

## 7d. Capture limits and bulk labelling (implemented)

* `dataset_max_per_freq` (global, default 5, 0 = off): the writer does not store another clip of a channel (frequency rounded to
  1 kHz) while that many **unlabeled** clips of it are waiting. Confirming, rejecting, purging or expiry frees room. Counted as
  `skipped_limit` in `/api/dataset`. `dataset_quarantine_mb` / `dataset_quarantine_days` stay the overall limits.
* `POST /api/recordings/type?kind=other|review&fmin=&fmax=&freq=&t=&src=&st=&dry=1`: labels every matching non-voice recording of the
  list (voice and already labelled ones are skipped unless `overwrite=1`; at most 5000 per call). `dry=1` only counts. The web panel has an "overwrite already labelled" checkbox (sets `overwrite=1`); a clip already in quarantine gets its annotation rewritten too. Voice is never overwritten.

## 8. Order of work

1. This document (done, no behaviour change).
2. Prototype measurement of the raw-IQ listener and decimation cost; fix capture/geometry profiles.
3. Dataset Capture module (off by default) + quarantine + manifest.
4. "Signal type" field and confirmation flow in To review (done).
5. Manual ZIP export (done: SigMF + manifest; YOLO labels/images are generated on the URH side by a profile).
6. Python YOLO worker (separate process, suggestions only).
7. Optional dataset service and active learning.

After each stage: build, run the existing tests, compare scanner behaviour with capture off, no regression on RTL-SDR
or the other sources.
