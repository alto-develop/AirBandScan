<div align="center">

<img src="docs/logo.png" width="320" alt="AirBandScan">

### Automatic VHF airband scanner and voice recorder

Scans the aviation band (and HF through an upconverter) with one or several SDRs, records every voice call on its own,<br>
and lets you listen, browse, review and download them from a web browser.<br>
Also decodes satellite pictures: SSTV from the ISS and CubeSats, and Meteor-M LRPT weather images.

![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20Linux-1e90ff)
![Language](https://img.shields.io/badge/C%2B%2B-17-1e90ff)
![SDR](https://img.shields.io/badge/SDR-RTL--SDR%20%7C%20rtl__tcp%20%7C%20Airspy%20%7C%20Airspy%20HF%2B%20%7C%20SDRplay%20%7C%20HackRF%20%7C%20PlutoSDR-1e90ff)
![License](https://img.shields.io/badge/license-GPLv3-1e90ff)

[Features](#features) · [Supported SDRs](#supported-sdrs) · [Screenshots](#screenshots) · [Install](#install) · [Usage](#usage) · [Satellites](#satellite-images-sstv-and-meteor-lrpt) · [Lists and review](#frequency-lists-review-queue-and-scan-modes) · [Several SDRs](#several-sdrs) · [Telegram](#telegram-notifications) · [Export](#export-archives-per-list-to-disk-and-telegram) · [Anti-jam](#anti-jam-a-strong-neighbour-fake-calls) · [ADS-B](#ads-b-aircraft-from-readsb--dump1090) · [How it works](#how-it-works) · [API](#http-api)

### Support the project

<a href="https://ko-fi.com/dhihacker" title="Support me on Ko-fi"><img src="https://storage.ko-fi.com/cdn/kofi2.png?v=3" height="36" alt="Support me on Ko-fi"></a>

</div>

---

## Features

- 📡 **Automatic scanning:** hops across your frequency ranges (118–137 MHz by default) and stays on a range while someone is talking.
- 🎙️ **Records every call:** each transmission is saved on its own, with a short pre-roll so the first word isn't cut off.
- 🗣️ **Voice detection:** a built-in speech detector separates real voice from data bursts, dead carriers, tones and noise.
- 🎧 **Play in the browser:** click a waveform to seek, or turn on auto-play for new calls.
- 💾 **MP3 and WAV:** voice calls are saved as MP3 automatically; any recording can be downloaded as MP3 or WAV.
- 🌈 **Spectrum page:** live spectrum, waterfall and activity history, plus a spectrogram of every signal that was *not* recognised as voice.
- ✈️ **Voice only:** ACARS and VDL2 data channels are ignored by default.
- 📻 **AM or NFM:** AM for the airband, or narrow-band FM (marine, PMR, amateur, business radio), with 8.33 / 25 / 12.5 / 6.25 / 5 kHz channel rasters.
- 🛰️ **Satellite images:** SSTV pictures from the ISS (ARISS events, PD120 / PD180) and CubeSats (Robot 36 / 72, Martin, Scottie, all PD modes), and **Meteor-M N2-3 / N2-4 LRPT** weather images (false-colour composite plus every MSU-MR channel), decoded live and kept in a gallery. Doppler is followed automatically, so no tracking software is needed.
- 📋 **Frequency lists and a review queue:** CSV lists with rules (auto / voice / ignore) and modulation per frequency; scan modes *search*, *lists* and *new*; doubtful recordings wait in **To review** with Keep / It's voice / Ignore buttons.
- 🔀 **Several receivers at once:** any number of RTL-SDR, SDRplay and other devices, each with its own mode, lists, gain and ppm (`[rx NAME]` sections); the recordings are mixed into one view.
- 📻 **HF 2–15 MHz through an upconverter** (`converter_mhz`) with AM and USB/LSB demodulation.
- 🛡️ **Anti-jam:** the noise shelf lifted by a strong neighbour is measured and can be compensated; steady non-voice frequencies are silenced for a while. See [Anti-jam](#anti-jam-a-strong-neighbour-fake-calls).
- 📨 **Telegram:** live calls to several groups (e.g. HF amateur and aviation, each with its own lists), plus scheduled **ZIP export archives** per list to disk or Telegram chats.
- 🔊 **Icecast** live MP3 stream, **Prometheus / Grafana** metrics, an **ADS-B** page (from readsb / dump1090) and a **Digital** page that classifies digital-looking signals (DMR, LoRa, FSK...) without decoding them.
- 💽 **Space saving:** `wav_policy = mp3_only` drops the WAV of voice calls; Keep protects recordings.
- ⚙️ **Web settings:** device, gain, ranges, thresholds and MP3 options, all from the browser.
- 🖥️ **Single native program:** C++17, no Python, runs as a desktop app or headless server on Windows and Linux; open it from any phone or PC on your network.

## Supported SDRs

| SDR | Models | Sample rates | Build requirement |
|---|---|---|---|
| **RTL-SDR** | Any RTL2832U dongle: RTL-SDR Blog V3 / V4, Nooelec NESDR (Mini, SMArt), generic R820T / R820T2 / R828D / E4000 sticks | 1.024 – 3.2 MS/s (2.4 recommended) | `librtlsdr` (always required) |
| **RTL-SDR over the network** | Any `rtl_tcp` server: `rtl_tcp` on a Raspberry Pi / PC, SDR++ / SDR# rtl_tcp server, Android "RTL-SDR driver" | 1.024 – 3.2 MS/s (2.4 recommended; LAN bandwidth ≈ 2 bytes per sample) | none (built in) |
| **Airspy** | Airspy R2, Airspy Mini | 2.5 · 3 · 6 · 10 MS/s | `libairspy` (optional) |
| **Airspy HF+** | Airspy HF+ Dual Port, HF+ Discovery (VHF input: 60 – 260 MHz) | 192 – 912 kS/s (768 recommended) | `libairspyhf` (optional) |
| **SDRplay** | RSP1, RSP1A, RSP1B, RSP2, RSPduo, RSPdx, RSPdx R2 | 2 – 10 MS/s | SDRplay API 3.x (optional) |
| **HackRF** | HackRF One | 2 – 10 MS/s | `libhackrf` (optional) |
| **PlutoSDR** | ADALM-Pluto (Rev B/C/D), Pluto+ and other AD9361/AD9363 boards over **USB or Ethernet** | 2.4 – 10 MS/s (2.4 recommended) | `libiio` 0.x or 1.x (optional) |
| **IQ WAV file** | 8- or 16-bit stereo I/Q recordings (e.g. from SDR#, SDR++, SDRuno) | from the file | none (built in) |

- Optional drivers are detected automatically at build time; only the SDRs that were found appear under **Settings → Device type**.
- A wider sample rate covers more of the airband at once (fewer hops), but uses more CPU.
- **RTL-SDR Blog V4** needs the [rtl-sdr-blog](https://github.com/rtlsdrblog/rtl-sdr-blog) driver, a newer `librtlsdr` than most Linux distributions ship.
- **Airspy HF+** has a narrow bandwidth (under 1 MHz), so it hops through 118–137 MHz in about 30 steps. For quicker coverage, narrow the scan ranges to your local frequencies. Gain `-1` turns on AGC; 0–48 sets the attenuator (48 = none).

### RTL-SDR over the network (rtl_tcp)

Put the dongle next to the antenna and run AirBandScan on another computer.
1. On the computer with the dongle, start the server so it listens on the network:
   ```bash
   rtl_tcp -a 0.0.0.0          # Debian / Raspberry Pi OS: sudo apt install rtl-sdr
   ```
2. In AirBandScan, choose **Settings → Device type → RTL-SDR (rtl_tcp)** and enter the server as `host:port`, e.g. `192.168.1.20:1234` (port 1234 is the default). **Test** checks the connection.

Gain, ppm and bias-T are sent to the server. A 2.4 MS/s stream is about 4.8 MB/s, so wired Ethernet or good Wi-Fi is needed. rtl_tcp has no security: only use it on a trusted network.

### PlutoSDR

- **Connection:** set **Settings → Pluto address**.
  - USB: leave it empty, or use `ip:192.168.2.1`; a Pluto on USB also shows up as a network card at that address.
  - Ethernet (Pluto+, or a Pluto with a USB-Ethernet adapter): `ip:<address>`, e.g. `ip:192.168.1.50` or `ip:pluto.local`.
  - A specific USB device: `usb:1.4.5`. **Detect** lists the Plutos found by USB scan and mDNS.
- **Airband frequencies:** a stock Pluto (AD9363) only tunes 325 – 3800 MHz. Enable the AD9364 range (70 MHz – 6 GHz) once:
  ```bash
  ssh root@192.168.2.1          # password: analog
  fw_setenv attr_name compatible
  fw_setenv attr_val ad9364
  reboot
  ```
  Without this, AirBandScan reports that the Pluto rejected the frequency.
- **Gain:** `-1` = AGC (slow attack); 0 – 71 dB = manual.
- **Sample rate:** 2.4 MS/s is the safe choice over USB 2.0 and the USB network link; higher rates may drop samples.

## Screenshots

<div align="center">

**Voice recordings**

<img src="docs/voice.png" width="900" alt="Voice recordings page">

**Spectrum & undecoded signals**

<img src="docs/spectrum.png" width="900" alt="Spectrum page">

**Satellites (SSTV & Meteor-M LRPT)**

<img src="docs/satellites.png" width="900" alt="Satellites page">

**Settings**

<img src="docs/settings.png" width="900" alt="Settings page">

</div>

## Install

### Download (prebuilt)

Ready-to-run packages are on the **[Releases](https://github.com/dhihacker/AirBandScan/releases)** page:

| System | File |
|---|---|
| Windows 64-bit / 32-bit | `airbandscan-*-windows-x64.zip` / `-windows-x86.zip` |
| Linux 64-bit / 32-bit | `airbandscan-*-linux-x86_64.tar.gz` / `-linux-i386.tar.gz` |
| Raspberry Pi 64-bit / 32-bit OS | `airbandscan-*-raspberrypi-arm64.tar.gz` / `-raspberrypi-armhf.tar.gz` |

Linux and Raspberry Pi builds need Debian 12, Ubuntu 24.04, Raspberry Pi OS (bookworm) or newer, plus
`sudo apt install librtlsdr0 libairspy0 libairspyhf1 libhackrf0 libiio0 libmp3lame0`. Releases are built by
[GitHub Actions](.github/workflows/release.yml) whenever a version tag such as `v1.0.0` is pushed.

### Build from source

#### Linux (Debian / Ubuntu)

```bash
sudo apt install build-essential cmake ninja-build pkg-config librtlsdr-dev libmp3lame0
# optional: libairspy-dev libairspyhf-dev libhackrf-dev libiio-dev   (SDRplay: install the SDRplay API 3.x)
# SDRplay API 3.07 or newer builds as is (RSP1B needs 3.14, RSPdx R2 needs 3.15).
# Without the API, or to skip it:  cmake -S . -B build -G Ninja -DWITH_SDRPLAY=OFF

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build
./build/airbandscan
```

Fedora: `rtl-sdr-devel lame-libs` · Arch: `rtl-sdr lame`

#### Windows (MSYS2)

Open the **MSYS2 UCRT64** shell:

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja \
  mingw-w64-ucrt-x86_64-pkgconf mingw-w64-ucrt-x86_64-rtl-sdr mingw-w64-ucrt-x86_64-lame
# optional: mingw-w64-ucrt-x86_64-hackrf mingw-w64-ucrt-x86_64-libiio
# Airspy HF+: MSYS2 has no package; see the libairspyhf step in .github/workflows/release.yml

cmake -S . -B build -G Ninja
ninja -C build
./build/airbandscan.exe
```

32-bit Windows: MSYS2 no longer packages librtlsdr for 32-bit, so build it from
source; see the `windows-x86` job in [`.github/workflows/release.yml`](.github/workflows/release.yml).

The needed DLLs are copied next to `airbandscan.exe`, so it also starts with a double-click.
For an RTL-SDR on Windows, install the WinUSB driver with [Zadig](https://zadig.akeo.ie/).

### Docker

The image compiles AirBandScan from source with the [RTL-SDR Blog driver](https://github.com/rtlsdrblog/rtl-sdr-blog),
so RTL-SDR Blog V4 dongles work, as do the other SDRs. Nothing in it is x86-specific, so it should also build on a Raspberry Pi (64-bit or 32-bit OS).

```bash
git clone https://github.com/dhihacker/AirBandScan.git
cd AirBandScan
docker compose up -d --build
```

Open **http://\<host-ip\>:8080/**. The settings (`airband.conf`) and recordings are kept in the Docker volumes
`airbandscan_config` and `airbandscan_recordings`. USB SDRs are passed in through `/dev/bus/usb`, so a dongle can be
replugged without restarting the container; network SDRs (rtl_tcp, PlutoSDR over IP) need nothing extra.
The kernel DVB driver is detached from the dongle automatically, so nothing has to be blacklisted on the host.

> **MP3:** LAME is loaded at run time (`libmp3lame.so.0` / `libmp3lame-0.dll`). If it is
> missing, a `lame` or `ffmpeg` command on `PATH` is used instead. Without either, WAV still
> works and the Settings page tells you MP3 is unavailable.

## Usage

```
airbandscan [-c airband.conf] [-p 8080] [-d recordings] [--no-autostart]
airbandscan --decode-sstv FILE | --decode-lrpt FILE [--meteor m2x|m2] [-o DIR]
```

1. Plug in your SDR and start `airbandscan`.
2. Open **http://localhost:8080/**, or `http://<computer-ip>:8080/` from a phone or tablet.
3. Under **Settings**, choose your device, set the gain (about 30–40 dB on an RTL-SDR) and enter your local frequencies.
4. Calls appear on **Voice recordings** as they happen.

On first start a commented `airband.conf` is created; see [`airband.conf.example`](airband.conf.example).

### Tips

| Tip | Why |
|---|---|
| List only the frequencies used near you, e.g. `118.1-119.0, 121.5-122.0` | One RTL-SDR sees about 1.9 MHz at a time; 118–137 MHz needs 10 hops, and calls on another range are missed while one is being recorded |
| Use a fixed gain rather than AGC | AGC makes the noise floor move |
| Too much noise saved as voice? Raise **Voice threshold** | Lower it if weak calls land on the Spectrum page |
| Don't want ATIS / VOLMET? Add them to **Ignore** | Continuous broadcasts are otherwise split every *Maximum length* seconds |
| Scanning FM radio (marine, PMR446, amateur)? Set **Modulation** to *NFM*, **Channel width** 12.5 kHz (25 kHz channels: 16 kHz) and the matching **Channel raster**, e.g. 6.25 or 12.5 kHz | Airband voice is AM; most other VHF/UHF voice is narrow FM. All scan ranges use the same modulation |

## Satellite images (SSTV and Meteor LRPT)

Open **Satellites**, choose a satellite and press **Start receiving**. The SDR then stays on
that frequency instead of scanning the airband. **Stop & resume scanner** goes back to scanning.
The mode you used last is the one started at launch.

| Preset | Frequency | What you get |
|---|---|---|
| **ISS — SSTV** | 145.800 MHz FM | ARISS SSTV events, usually PD120 or PD180 (640 × 496) |
| **Meteor-M N2-3 / N2-4 — LRPT** | 137.900 MHz (137.100 MHz alternate) | 1568 px wide MSU-MR images: 221 false-colour composite + each channel |
| **Other** | any | SSTV from CubeSats or amateur stations (e.g. 435–438 MHz), or LRPT on another frequency |

- **Leave it running:** every SSTV picture is found by its VIS header and saved on its own. A Meteor pass is saved when its signal has been gone for 90 s. Pictures appear in **Decoded images** and update live while they arrive.
- **No tracking needed:** Doppler (±3.5 kHz) and dongle frequency error (up to ±20 kHz for LRPT) are followed automatically.
- **SSTV modes:** PD50, PD90, PD120, PD160, PD180, PD240, PD290, Robot 36, Robot 72, Martin M1 / M2, Scottie S1 / S2 / DX. Slant from the transmitter's clock error is corrected from the sync pulses.
- **Meteor LRPT:** 72 ksym/s OQPSK with NRZ-M (N2-3 and N2-4); choose *N2 (QPSK)* for recordings of the retired Meteor-M N2. The 80k interleaved test mode is not supported.
- **Antenna:** a V-dipole or QFH tuned for 137 MHz for Meteor; a vertical or small Yagi for the ISS. LRPT needs a clear sky view; SSTV from the ISS works with a simple antenna.
- **SDR:** any of the supported SDRs. An RTL-SDR runs at 1.024 MS/s in satellite mode to save CPU; other SDRs use the sample rate from Settings. PlutoSDR needs the AD9364 range for 137 / 145 MHz.
- **Orientation:** on northbound passes the Meteor image is upside down (north at the bottom). That is how the satellite scans.

Find pass times with any satellite tracker (Heavens-Above, Gpredict, the ARISS SSTV event page).

### Decode a recording from the command line

```bash
# SSTV from receiver audio (any WAV: from a radio, SDR# / SDR++ audio recording, …)
airbandscan --decode-sstv iss_pass.wav -o pictures

# Meteor LRPT from an IQ recording centred on the signal (≥ 144 kS/s), 8-bit soft symbols (.s) or CADUs (.cadu)
airbandscan --decode-lrpt meteor_baseband.wav -o pictures
airbandscan --decode-lrpt old_meteor_m2.wav --meteor m2 -o pictures   # retired Meteor-M N2 (QPSK)
```

## How it works

```
 SDR ──► range hopping ──► FFT + noise learning ──► detection ──► per-call channel ──► AM / NFM demod ──► voice check
                                                                                                      │
                                       Voice recordings (WAV + MP3)  ◄── voice ───────────────────────┤
                                       Spectrum & undecoded (+ spectrogram) ◄── not voice ────────────┘
```

Satellites (one SDR, instead of the scanner):

```
 SDR ──► channel ──► FM demod ──► 1900 Hz FM-to-frequency ──► VIS header ──► sync-locked lines ──► SSTV picture
     └─► channel ──► (O)QPSK demod (x⁴ FFT acquisition, Costas, Gardner) ──► Viterbi r=½ K=7 ──► NRZ-M
         ──► 1ACFFC1D frame sync ──► derandomise ──► Reed-Solomon (255,223)×4 ──► CCSDS packets ──► MSU-MR JPEG ──► image
```

1. **Scan:** ranges are split into windows of 80 % of the sample rate; the scanner hops between them.
2. **Detect:** every 20 ms a Welch-averaged FFT is compared with each window's learned noise floor.
   A signal `start_level` dB above noise opens a call, snapped to the 8.33 kHz airband raster;
   it closes after `timeout_ms` below `stop_level`.
3. **Record:** each call gets its own channelizer and AM or NFM demodulator (8 kHz mono audio), seeded with a
   pre-roll so nothing is clipped, and a squelch gate removes the hiss before and after the carrier.
4. **Classify:** pitch periodicity, pitch movement, loudness variation and modulation depth decide
   *voice* or *not voice*. You can move any recording between the two lists yourself.

### Recordings on disk

```
recordings/2026-10-14/20261014-131915-832-0119700.wav    audio (8 kHz mono)
                                               ….mp3    MP3
                                               ….spg    spectrogram
                                               ….meta   time, frequency, level, verdict
```

The list is rebuilt from the `.meta` files at start-up, so recordings can be copied, moved or deleted with normal file tools.

Satellite images go to `recordings/images/YYYY-MM-DD/`: `<id>.png` (picture or LRPT composite), `<id>_thumb.png`,
`<id>_ch1.png` … (LRPT channels) and `<id>.imeta`.

## Frequency lists, review queue and scan modes

* **Three classes.** Every detected call is *voice*, *doubtful* (score between `doubtful_threshold` and
  `voice_threshold`) or *not voice*. Doubtful ones wait on the **To review** page (best score first; keys
  `J/K` move, `V` voice, `X` not voice, `D` delete, `S` keep, `Space` play).
* **Frequencies page.** One row per frequency with counts, time, average score and a hint
  ("looks like voice" / "looks like interference"). *Voice always* makes the frequency count as voice
  for future recordings (the real classifier score stays visible, with a "by frequency rule" badge) and
  re-labels the existing ones; *Ignore* stops recording it. Frequencies match within ±4 kHz.
* **Lists** are plain CSV files in `lists_dir` (`freq_mhz,label,modulation,bandwidth_hz,rule`; rule is
  `auto`, `voice` or `ignore`). The buttons write `known.csv` and `interference.csv`; import/export your own
  lists on the Frequencies page. Files edited by hand are picked up within a few seconds.
  With a header row the columns may be in any order (`freq_mhz`, `label`, `modulation`, `bandwidth_hz`, `rule`;
  other columns are ignored). `modulation` (`am`/`nfm`) and `bandwidth_hz` override the global settings for
  that channel, empty means "use the global value". The `label` is stored with each recording and shown next to it.
* **Scan mode** (per receiver): `search` records everything except ignored frequencies; `lists` records only the
  frequencies of the active lists (the scan ranges are replaced by windows packed around them; `active_lists` can be set per receiver, so an HF receiver
  can follow `known_hf` only; the `ignore` entries of every list, e.g. those made with Ignore in the UI, apply to all receivers whatever their `active_lists`), and `lists_in_ranges = 1` additionally limits them to the receiver's `ranges`); `new` searches
  but skips what is already listed.
* The Voice page can be browsed by **day** and **frequency** with pages instead of an ever-growing list.

### State of the radio environment for other programs (`/api/interference`)

A read-only JSON endpoint for programs that combine several sources, such as RF Analytics Hub. Per receiver (one sensor each):
`sensor_id`, `band` (HF/VHF/UHF), `range_mhz`, `calibration_profile` (e.g. `g29.7_ppm0_conv0.000_discone_vhf_fm_notch`: it changes when the
gain, ppm, converter, antenna or filter change, so an old baseline is not mixed with a new one), `metadata` (device, antenna, filter, gain, ppm,
converter, sample rate), `state` (`normal` / `suspected` / `unknown`), `data_validity` (`valid` / `degraded` / `invalid`),
`measurement_quality` (score, gain level, `overload_detected`, `adc_clipping_pct`, notes), `metrics` (`noise_floor_delta_db` = the noise shelf of
the anti-jam measurement, its maximum over the windows, `wideband_coincidence`, overload counters, number of silenced frequencies) and
`interference` (`suspected`, `reasons`, the silenced frequencies/neighbourhoods).

Honest states: while the receiver is not running, or for 30 s after the start and 60 s after the gain guard changed the gain, `data_validity` is
`invalid`/`degraded` and `state` is `unknown`, never `normal`. `suspected` needs at least one reason: `noise_shelf` (>= 6 dB),
`gain_reduced`, `overloads` (at least `antijam_gain_overloads` per minute), `wideband_coincidence` (two ghosts opened together within the last
5 minutes; needs `ignore_wideband = 1`, see `coincidence_enabled`) or `silenced_frequencies`. Levels are relative (dB above the learned noise),
not absolute power. Settings (per receiver unless noted):

```
sensor_id = abs_node01_hf_rsp1   ; lower case, digits, _ and -; empty = abs_<receiver name>
antenna = loop_5_30mhz           ; free text, only reported
filter = none
site = site01_roof               ; global
```

The web port has no password: do not expose it to the Internet.

#### Push to the RF Analytics Hub (optional)

With `hub_enabled = 1` and `hub_url = http://HOST:8084` (Settings → RF Analytics Hub, `hub_token` if the Hub has authorization, `hub_interval_s` 5–300,
default 10) every receiver is registered in the Hub as a sensor (`/api/v1/sensors/register`, again when its `calibration_profile` changes) and sends
a telemetry packet (`/api/v1/telemetry`) every interval and at once when its state changes, plus a heartbeat in between. The packet holds the
range as `frequency_mhz` / `bandwidth_khz` / `freq_low_mhz` / `freq_high_mhz`, `measurement_quality`, `data_validity` and in `metrics`: the state,
`noise_floor_delta_db`, `wideband_coincidence`, overload counters and the reasons. Receivers behind one antenna, amplifier or splitter see the same
interference and must not confirm each other: they share `independence_group` (per receiver; by default the `site`, so all receivers of the site are
one group; give a receiver its own value only if it has its own antenna chain). `hardware_profile` (default `rtlsdr` / `sdrplay`) is the sensor
profile name in the Hub. Settings → RF Analytics Hub has a *Test connection* button. The token is stored in `airband.conf`, never shown by the web
interface and sent in a curl config file, not on a command line. A Hub that is down is retried with a growing pause and never disturbs the
scanner. Test: `ninja -C build hub_test && ./build/hub_test`.

### Extra classifier features (recorded, not used for the decision)

Every recording also stores three measurements in its `.meta` and API record: `hf_ratio` (share of audio energy
above 2.5 kHz), `flatness` (spectral flatness 0.3-3.4 kHz; 0 = harmonic, 1 = white noise) and `steady_frac` (share
of frames within 1.5 dB of the median loudness; a held tone or carrier is close to 1). White noise gives
`hf_ratio` about 0.38, voice usually well below. They show in the tooltip of the score tag, and the Frequencies
page uses them for two extra hints: *noise-like spectrum* (digital mode or noise?) and *steady carrier or tone*
(stuck transmitter or spur?). The thresholds are first guesses that have not been tuned on real recordings:
use the To review queue to confirm or reject, then adjust before letting these features change decisions.

## SDRplay gain (RSP1 and others)

**How the driver gets its parameters.** AirBandScan talks to the SDRplay API 3.x directly (not through SoapySDR). `gain_db`, `sdrplay_ifgr` and
`sdrplay_lna_state` of the receiver are read from the configuration and written into the tuner gain structure of the API (`gRdB` and `LNAstate`),
then applied with `sdrplay_api_Update`. AGC is off in manual gain. DC and IQ correction are on. The IF bandwidth follows the sample rate
(1.536 MHz up to 2 MS/s, 5 MHz for 4 MS/s, 6, 7 or 8 MHz above).

There are **two gain stages**, and both work "backwards", as reductions:

- **IF stage** (`gRdB`, 20..59 dB). `gain_db` drives only this one: `gRdB = 59 - gain_db`, limited to 20..59, so `gain_db = 39` or more is the
  least reduction (IFGR 20) and `gain_db = 20` is IFGR 39. `sdrplay_ifgr` sets it directly.
- **RF stage** (`LNAstate`, `sdrplay_lna_state`). 0 is no reduction (the most sensitive). The **RSP1 has states 0..3**, the RSP1A 0..9. The
  driver cuts a larger value for an RSP1 to 3. `gain_db` never changes it.

Therefore **changing `gain_db` between 20 and 40 only moves the IF stage; it cannot cure an overloaded front end.** If the recordings are in
the noise at both values, the strong signals (FM broadcast 88–108 MHz, TV, a nearby transmitter) are most likely overloading the input before the
IF stage: the RSP1 has no FM notch filter (the RSP1A has one). What helps is the RF stage and the antenna side:

1. Set `sdrplay_lna_state = 1`, then 2, then 3, with `sdrplay_ifgr = 20..30`, and compare the noise shelf in Settings → Anti-jam and the number of
   recordings that are not voice. Every step adds several dB of reduction before the first mixer; the weak signals lose that much, so stop at the
   first step that clears the shelf.
2. Watch the **overloads** counter of the receiver (Settings → Anti-jam, metric `airbandscan_sdr_overloads_total`). If it grows, the input is clipping:
   raise the LNA state first, then the IF reduction. If it stays at 0 and the floor is still high, the noise comes from the antenna system.
3. Put an FM band-stop filter (or a 118–137 MHz band-pass) in front of the splitter, and check that no receiver on the splitter feeds Bias-T into it
   (a splitter without DC block loses 10–15 dB and passes the DC to the others).
4. A lower sample rate (2–4 MS/s) lets the IF filter be narrower, so less out-of-band power reaches the ADC than at 8 MS/s with the 8 MHz filter.
5. If the RSP1 is still 10 dB or more behind an RTL-SDR on the same antenna without the splitter, check the antenna cable and the SMA connector.

## HF through an upconverter, USB/LSB

For HF (for example 2-15 MHz) with an upconverter, set **Converter (MHz)** (`converter_mhz`, for a 125 MHz converter `converter_mhz = 125`), per receiver
in the Receivers panel or globally. The SDR is then tuned to *frequency + converter* while ranges, lists, the spectrum page and the recordings keep
the **real** frequencies: `ranges = 2-15` is heard at 127-140 MHz. It is meant for a converter with the oscillator above the signal (no spectrum inversion).
The same works with an RSP1 (or any other SDR) and an RTL-SDR.

`modulation = usb` or `lsb` (global, per receiver or per list entry: column `modulation`) selects the SSB demodulator (300-2800 Hz audio, slow AGC).
`modulation = cw` is a Morse mode: USB with a narrow 400-1000 Hz filter and a 700 Hz tone (the frequency is the carrier; no decoder, just a clean audible tone).
`modulation = auto` picks the mode by band: below 30 MHz AM inside the shortwave broadcast segments, otherwise LSB below 10 MHz and USB above; 30 MHz and up stays AM. A list entry's `modulation` column always wins, so put `usb`/`lsb`/`am` there for exceptions (e.g. Volmet). Note: with the default `modulation = am` an HF receiver demodulates SSB/CW as AM and the recordings sound like noise.
The frequency of an SSB entry is the **dial** (suppressed carrier) frequency, for example `5.505,Volmet,usb`.

* Use **lists** for SSB (`scan_mode = lists`): the dial is exact there, so the audio has the right pitch and is classified as voice.
* **Search mode** for SSB only sees the sideband at the scanner's frequency resolution (about 2 kHz per bin at 2.4 Msps), so the dial is an estimate
  (about 1-2 kHz off), the audio is shifted and often lands in *To review*. Use it to find activity, then put the dial frequency into a list.
* One RTL-SDR sees about 2 MHz at a time, an RSP1/RSP1A up to 8-10 MHz, so wide HF ranges are hopped: give it the bands you care about rather than all of 2-15 MHz.
* Test: `ninja -C build ssb_test && ./build/ssb_test` (synthetic USB speech through a 125 MHz converter).

## Speech activity (VAD)

Every call is also measured by a small built-in voice-activity detector (no extra software, nothing to install): the share of
the call that carries speech (`vad_frac`), the silence before the first and after the last speech (`vad_lead_ms`, `vad_tail_ms`) and the longest pause
inside (`vad_pause_ms`). The values are written to the `.meta` file, shown in the tooltip of the cards, and the Frequencies page
adds two hints: *no speech activity found* and *voice, but mostly silence*.

For now it is **measurement only**: it changes no voice / doubtful decision and cuts no audio, so you can compare it
with your own review decisions first. Setting `vad_engine = off` (per receiver or global) turns it off. The scanner never depends on
a neural model; `src/engine/vad.h` has a small `VadEngine` interface so an optional, run-time loaded engine can be added later.
Test: `ninja -C build vad_test && ./build/vad_test`.

## Telegram notifications

Settings → **Telegram** sends selected calls to a chat: a spectrogram picture with the frequency, label, time,
length, receiver and score, followed by the audio as an MP3 (or the WAV when LAME is not available).

1. In Telegram, talk to **@BotFather**, create a bot and copy its token; add the bot to your chat or channel
   (as admin for a channel) and note the chat id (`-100…`, `@channel`, or your own user id).
2. Enter the token and chat, choose **What to send** (voice; voice and doubtful; everything) and save. **Send test
   message** checks the token and chat.
3. To send only particular frequencies, put them in a list (Frequencies page, or an imported CSV) and write its
   name in **Only these lists**. *ignore* entries never match. Minimum score and length filter further.

Calls per minute are limited (default 6, Telegram allows about 20 messages a minute per group); what the limit
swallows is counted (`airbandscan_telegram_skipped_total`) and announced in the chat. HTTPS goes through the `curl`
tool (install it if missing: `sudo apt install curl`), so no TLS library is needed. The bot token is saved in
`airband.conf` with owner-only permissions, is not shown again in the web page, and never appears on a command line.
Keep the chat private: recordings of radio traffic may be subject to local rules about publishing them.
For a self-hosted Bot API server set `telegram_api_url` in `airband.conf`.

If the status shows `curl: (28) Operation timed out` or `(7) Failed to connect`, this machine cannot reach `api.telegram.org`. The program already waits 15 s for the connection and repeats the call over IPv4 (a common fix for broken IPv6). If that does not help, check DNS and the firewall (`curl -4 -v https://api.telegram.org` from the same machine) or set **Proxy** (`telegram_proxy = socks5h://host:1080` or `http://host:3128`; a password inside the proxy URL is masked in the web page and kept only in the config file and in a temporary file with owner-only permissions).

### Several groups (`[telegram NAME]`)

Live notifications can go to separate chats, each with its own lists, receivers and filter, for example HF amateur bands and aviation.
The token, proxy and API URL stay global. Every call that matches several groups is sent to each of them. The plain `telegram_chat`
above is the group called `main` (only when it is set). Per-group rate limits and counters. Manage them in Settings → Telegram → Groups.

```
[telegram aero]
chat = -1001111111111
lists = tower,guard
rx = main,rx2          # empty = any receiver
filter = voice         # voice | voice+review | all
min_score = 0.3
per_min = 6

[telegram ham]
chat = -1002222222222
lists = ham20,ham40
filter = voice+review
image = 0
```

Keys: `chat` (required), `lists`, `rx`, `filter`, `min_score`, `min_duration_s`, `per_min`, `image`, `enabled`.

## Disk space: WAV and MP3

Every recording is a WAV (8 kHz, 16 bit, about 58 MB per hour of transmission), and voice recordings also get an MP3 (32 kbit/s, a quarter of that size).
The WAV is also what the classifier is checked against (reviewing, "Voice always", "Not voice"), so it is not removed by default.

* `wav_policy = mp3_only` (Settings → Storage): after the MP3 is written, the WAV of **voice** recordings is removed within a minute. That saves about 75% of
  the space of the voice recordings. The player then plays the MP3, the waveform thumbnail (`.peaks`, 220 bytes) is kept, and the WAV download button disappears.
* `wav_days = N` with `wav_policy = keep`: the WAV of voice recordings is removed when it is older than N days, the MP3 stays.
* Never touched: recordings in *To review* (doubtful) and "other", recordings marked **Keep**, and any voice recording without an MP3.
  `mp3_auto = 1` must be on, otherwise there is nothing to fall back to.
* Removal cannot be undone and the policy also applies to the older recordings. `retention_days` and `max_storage_gb` still remove whole recordings.

## Digital-looking signals (DMR, LoRa, FSK...)

The **Digital** page lists frequencies whose recordings look like digital signals. **Nothing is decoded** and no voice / doubtful decision depends on it; the point is to see
what is on the air and to be able to put the frequency on the *Ignore* list.

* When a transmission opens, the scanner measures the width of the peak in its spectrum (6 dB and 15 dB below the maximum). This costs a few bin comparisons once per transmission and
  does not touch the scanning loop. The width and a guess (`dig_class`) are written to the `.meta` file: `bw6_hz`, `bw15_hz`, `dig_class`.
* Classes, all of them guesses: **narrow data** (FSK / PSK / modems; from the audio features), **about 12.5 kHz** (DMR / NXDN / P25?: 7-18 kHz wide, flat-topped, steady),
  **about 25 kHz** (VDL2 / TETRA?) and **wideband** (50 kHz and more: LoRa, spread spectrum, video?). Recordings judged to be voice are never labelled digital.
* The width is counted in bins of the scan window (about 2.3 kHz at 2.4 Msps), so it is only a rough measure and a narrow digital signal cannot be told from an AM carrier by width alone.
  Wide signals open several channels next to each other; the Digital page shows them as one frequency each.
* Thresholds are first guesses: check them against the frequencies you know and tell me which ones are wrong.
* Test: `ninja -C build digital_test && ./build/digital_test`.

## ADS-B (aircraft from readsb / dump1090)

AirBandScan does not decode Mode S itself. A decoder runs next to it on its **own RTL-SDR**; AirBandScan reads its `aircraft.json` and shows the **ADS-B** page:
a table of the aircraft (callsign, hex, altitude, speed, track, distance, bearing, RSSI), a radar view that needs no internet map (north up, range rings, the
longest distance seen in each 10° of bearing since midnight) and the metrics `airbandscan_adsb_*`.

1. Install a decoder, for example [readsb](https://github.com/wiedehopf/readsb) or dump1090-fa, and give it a dedicated dongle:
   `readsb --device-type rtlsdr --device 1 --gain auto --write-json /run/readsb --net` (the 1090 MHz antenna and a filter help a lot).
2. Settings → ADS-B: turn it on and enter the decoder output, either the file `/run/readsb/aircraft.json` or the URL of its web server
   (`http://127.0.0.1:8080/data/aircraft.json`), and your position in decimal degrees (distance, bearing and the range plot need it).
3. **Do not let both programs open the same dongle.** Give the ADS-B dongle its own serial (`rtl_eeprom -s 1090`) and set `device_serial` for the receivers of
   AirBandScan, so that the scanner never takes it.

Keys: `adsb_enabled`, `adsb_source`, `adsb_lat`, `adsb_lon`, `adsb_interval_s` (default 2). Aircraft not heard for 60 s are dropped. Test: `ninja -C build adsb_test && ./build/adsb_test`.

## Optional helpers for lists

- **8.33 kHz channel names.** Lists taken from AIP / OpenAIP use channel names (120.705, 120.710, 120.715) that differ from the real frequency
  (120.700, 120.708333, 120.716667). Tick *8.33 kHz channel names* when importing a CSV, add `?channels=1` to the import URL, or call the
  column `channel` in the header, and the names are converted on import (names end in .x00 .x05 .x10 .x15 .x25 .x30 ...; others are
  refused with the line number). An empty label becomes `ch 120.705`, so the original name is not lost. Off by default; the saved list
  holds the real frequencies.
- **Window centre away from the list frequencies** (`center_avoid_khz`, per receiver, 0 = off, 50-100 is a sensible value). Every window of
  `scan_mode = lists` has a DC spike and an image in its centre. With this option the centre moves (as far as the window still covers its
  group) until no list frequency is within that distance. If there is no room, the window stays as it was.

## Anti-jam (a strong neighbour, fake calls)

A strong transmitter close to the antenna (or in another band) overloads the receiver, lifts the noise floor and produces fake calls and
long steady "signals". Three steps, from harmless to active; only the first one is always on.

1. **Measurement.** Per receiver and window the *noise shelf* is measured: the median level above the learned floor over blocks of about 100 kHz
   (real signals are too narrow to move it). It is shown in Settings → Anti-jam, in the metric `airbandscan_jam_db{receiver}`, and stored in
   every recording (`jam_db` in the `.meta` file) so that recordings made under jamming can be told apart later.
2. **Adapt** (`antijam_adapt = 1`, per receiver, default off). The shelf, up to `antijam_max_db` (default 15), is subtracted from the detection
   level, so a lifted floor does not open channels while real calls (which stick out above the shelf) are still found. The learned floor catches up
   with the new level, so the compensation fades by itself. If the shelf is larger than the limit, lower the gain of that receiver
   (`gain_db`, or `sdrplay_ifgr`).
   **Gain guard** (`antijam_gain = 1`, per receiver, default off, needs a fixed gain). If the shelf stays above `antijam_gain_trigger_db`
   (10) for `antijam_gain_hold_s` (60), or the device reports overloads (SDRplay), the gain goes one step down: for RTL-SDR `gain_db` minus
   `antijam_gain_step_db` (3), at most `antijam_gain_floor_db` (12) in total; for SDRplay first the LNA state up to `antijam_lna_max`
   (3, the RSP1 limit), then the IF reduction. After `antijam_gain_recover_s` (900) of calm it goes back one step; if the trouble returns
   at once the recovery time doubles (up to 8 times). The configured gain is never exceeded. State: Settings → Anti-jam, metric
   `airbandscan_antijam_gain_level`, and a line in the log at every change.
3. **Silence steady signals** (`quarantine = 1`, global, default off). A frequency that gives `quarantine_strikes` (default 3) steady non-voice
   recordings in a row is not opened for `quarantine_minutes` (default 30); the pause doubles at every repeat up to `quarantine_max_minutes`.
   Voice, doubtful and Keep recordings clear it, and frequencies with the list rule `voice` are never silenced. **Voice guard** (`quarantine_voice_guard_h`, global, default 6; 0 = off): a frequency
   with a voice, doubtful, Keep or manual recording in the last N hours is never paused (a pause that is due is dropped and the strikes start over);
   the evidence is read from the stored recordings at start. For a neighbourhood (item 4) the same applies to voice in the same channel as its centre.
   Nothing is written to the lists,
   nothing is deleted, a restart starts clean. The pending and active pauses can be released in Settings → Anti-jam.
   **Early release and level decay** (both off by default, global): `quarantine_release_quiet_min` (e.g. 15) lifts a pause when no detection has been
   swallowed on that frequency (or neighbourhood) for that many minutes, i.e. the scanner kept looking and the interference did not come back.
   The repeat level is kept, so interference that returns is paused longer. `quarantine_level_decay_min` (e.g. 60) forgets one repeat level
   (and stale strikes) per that many quiet minutes, so a frequency that was bad three days ago does not drag the longest pause along for ever.
   Manual *Ignore* entries in the lists are never touched. Each zone has a state, shown in Settings → Anti-jam, in `/api/antijam` and in the Hub
   telemetry and `/api/interference` (`interference.zones`, only zones that are not NORMAL, at most 50 per receiver, with `state_changed_at`): `ACTIVE` (strikes counted, not paused yet),
   `PAUSED`, `CLEARED` (lifted early; reported for `quarantine_cleared_ttl_min`, default 10) and `WATCH` (pause over, repeat level still above 0).
   A change of state sends the telemetry at once. The decision is local; a Hub that is down changes nothing.
   **Pulsed interference and disk caps** (all off by default, global). A carrier that beeps (bursts every second or so) never counts as "steady",
   so the strikes above do not see it. `quarantine_repeat_count` (e.g. 6) with `quarantine_repeat_window_min` (default 10) pauses an exact frequency
   after that many non-voice, no-speech recordings within the window; voice, doubtful, Keep and manual items reset the count and a frequency
   with voice in the last 6 hours is never paused this way. `max_other_count` (e.g. 3000) and `max_other_gb` (e.g. 2) cap *Spectrum & undecoded*:
   the oldest are removed first; voice, To review, Keep and labelled recordings are never removed by these caps (labelled and kept ones still count).
   `max_storage_gb` remains the hard backstop for the whole disk (it is class-agnostic and may remove voice as well). With `voice_band_filter`
   the speech-band opinion is adopted only when it has pitch evidence, so band-limited noise bursts do not climb into To review.
4. **Ignore wideband** (`ignore_wideband = 1`, global, default off). Weak steady "ghosts" (spurs, intermodulation, one burst that opens
   several neighbouring channels at once) hardly ever repeat on the *same* frequency, so the strikes of item 3 never add up. With this option the
   strikes are also counted per neighbourhood (`wideband_radius_khz`, default ±25 kHz); two ghosts that open together (within 300 ms, same receiver)
   count double. A paused neighbourhood only swallows detections weaker than `wideband_max_peak_db` (default 12 dB above noise), so a real call gets
   through. A ghost is: not voice/doubtful/Keep/manual, steady, no speech found by the VAD (`vad_frac` < 0.02), weak, not a narrow digital signal
   (class `narrow`/`12k5`). Strong signals (a DMR beacon, say), frequencies with the rule `voice` and real traffic in the same channel
   (which resets the count) are never affected. Pauses use the same `quarantine_strikes/minutes/max_minutes`; it works without
   `quarantine = 1`. The neighbourhoods are shown in Settings → Anti-jam with a `±kHz` and can be released there.
   **Skirt** (`ignore_skirt = 1`, global, default off; needs `ignore_wideband`): a strong carrier with a comb of spurs around it (a digital
   interferer, say) or an analogue TV sound carrier (a ~50-100 kHz hump) produces dozens of separate silenced frequencies. With this option a paused
   neighbourhood whose edge is within `skirt_merge_khz` (default 100) of another paused one merges with it into one zone, up to
   ±`skirt_max_khz` (default 250). Spurs that appear later inside the skirt are swallowed at once; strong calls (above `wideband_max_peak_db`) still
   get through, and zones never merge across a frequency with voice, doubtful, Keep or manual recordings in the last `quarantine_voice_guard_h` hours.
   Release in Settings → Anti-jam removes the whole skirt.
5. **Rule `voice` needs speech** (`rule_voice_needs_speech = 1`, per receiver, default off). On a frequency where the list rule `voice` makes every
   recording voice, a recording in which the VAD found no speech at all (and the classifier no voiced audio) stays "not voice" instead (the reason says
   so). The frequency itself is never silenced. Needs `vad_engine = builtin`.

```
antijam_adapt = 1
antijam_max_db = 15
quarantine = 1
quarantine_strikes = 3
quarantine_minutes = 30
ignore_wideband = 1             ; optional
wideband_radius_khz = 25
wideband_max_peak_db = 12
ignore_skirt = 1                ; optional, merges neighbouring zones
skirt_merge_khz = 100
skirt_max_khz = 250
```

Test: `ninja -C build antijam_test && ./build/antijam_test`.

## Export archives (per list, to disk and Telegram)

`[export NAME]` sections (or Settings → Export, saved at once) collect recordings into ZIP archives on a schedule. Every profile exports what appeared since its
previous successful run (the first run covers the last day or interval), MP3 files plus an `index.csv` (time, frequency, label, receiver, duration, score, class, file).

```
[export aero]
lists = airports, volmet        ; list names, empty = every frequency
time = 03:00                    ; once a day (local time) ...
; every_hours = 6               ; ... or every N hours
keep_dir = 1                    ; keep the ZIP in exports/aero/
telegram_chat = -1001234567890  ; also send it to this chat or group

[export ham]
lists = ham-20m, ham-40m
every_hours = 12
keep_dir = 0                    ; only send to Telegram
telegram_chat = -1009876543210
```

* Different profiles can go to different Telegram chats, each with its own lists, receivers (`rx = a, b`) and schedule. The bot token is the one from the Telegram panel; the bot must be a member of the chat or group.
* `kind` = `voice` (default) | `voice+review` | `all`, `min_score` = 0..1, `with_meta` = 1 adds the `.meta` files.
* A Telegram file can be at most 50 MB: archives are split into parts of at most `max_part_mb` (45), named `NAME_from_to_partXofY.zip`. Nothing is sent when there is nothing new.
* After a failed delivery the same period is retried after 10 minutes (the archive is rebuilt); the status is shown in Settings → Export, `GET /api/export` and the metrics `airbandscan_export_*`.
* `delete_after = 1` deletes the exported recordings once every destination succeeded. Recordings marked Keep are never deleted. Off by default.
* Calls that started less than 5 minutes before a run are left for the next one.
* Test: `ninja -C build export_test && ./build/export_test`.

## Icecast live stream

Settings → Icecast streams the audio of calls as they are received to an Icecast (or Shoutcast-compatible
`SOURCE`) server as MP3, the way rtl_airband does. Configure host, port, mount, source user and password, bitrate (16-128 kbit/s),
and choose **one mixed mount** (`/airband`, simultaneous calls are mixed) or **one mount per receiver** (`/airband-NAME`).
Between calls the stream carries silence, so listeners stay connected; a lost connection is retried every 5 s.

* `icecast_lists` limits the stream to the frequencies of the named lists (empty = everything).
* Calls are streamed before they are classified, so the stream can also contain calls that later turn out not to be voice.
* Needs `libmp3lame` (same as MP3 recordings) and Icecast 2.4 or newer (`PUT`, with a fallback to `SOURCE`).
* The source password is stored in `airband.conf` (owner-only permissions), never shown again in the web page
  and never put on a command line. `GET /api/icecast` and the `airbandscan_icecast_*` metrics show the state.
* Test: `ninja -C build icecast_test && ./build/icecast_test` (fake Icecast server, no network).

## Monitoring: Prometheus and Grafana

`GET /metrics` returns Prometheus text format: per receiver `airbandscan_receiver_up`, `_sample_rate_hz`,
`_uptime_seconds`, `_detections_total`, `_dropped_blocks_total`, `_active_calls`, `_frames_per_second`;
`airbandscan_recordings{receiver,class}` (voice / doubtful / other in the store),
`airbandscan_recordings_added_total{receiver,class}` (counter since start), `airbandscan_storage_bytes`, and
`airbandscan_frequency_recordings{freq_mhz,class}` for the 30 busiest frequencies only (one series per frequency
would grow without limit).

Also: `airbandscan_noise_floor_dbfs` (learned noise floor: power in a 25 kHz channel, dBFS; depends on gain, so compare one receiver with the antenna
and with a 50 ohm load, or before and after a change: with a healthy VHF chain the floor with the antenna is 6-10 dB above the load),
`airbandscan_jam_db` (noise shelf), `airbandscan_antijam_gain_level`, `airbandscan_sdr_overloads_total`, `airbandscan_sdr_clip_ratio`
(RTL-SDR: share of samples at the converter limits) and `airbandscan_speech_snr_db` (mean speech SNR of the last hour per receiver).
Ready-made alert rules are in `contrib/prometheus/alerts.yml`.

**Clipping on RTL-SDR.** The 8-bit converter sits at 0 or 255 only when the input is overloaded, so the share of such samples tells it
directly (Settings → Anti-jam shows `clip %`). A block with 0.2 % or more counts as an overload event; these events also drive the
anti-jam gain guard (`antijam_gain`) of the RTL-SDR receivers, as the SDRplay overload reports do for the RSP1. Overloads come in short bursts with gaps,
so the guard counts them over the whole hold time: `antijam_gain_overloads` (default 20, per receiver) events within `antijam_gain_hold_s` count as
trouble; 0 means that any new event does.

**Speech SNR.** Every recording with speech gets `snr_db` (in the `.meta` file, on the cards as a tag): the power of the speech frames
against the power of the carrier-up frames without speech (pauses, lead, tail) found by the VAD. On AM the audio is normalised by the
carrier, so the pauses hold the noise of the channel. It is only measured, no decision uses it. Use it to tune gain per receiver: compare
`airbandscan_speech_snr_db` for several gain settings (a few hours each) and keep the one with the best SNR and no clipping. The method is
simpler than the amplitude-distribution estimate used by the ATCO2 project, so compare receivers with each other and not with their numbers.

1. Add the job from `contrib/prometheus/prometheus.yml` to your Prometheus configuration.
2. In Grafana: Dashboards → Import → upload `contrib/grafana/airbandscan.json` and pick your Prometheus data source.

The web interface has no password. `http_bind` is `127.0.0.1` by default; if Prometheus runs on another
machine, bind to the LAN address (not `0.0.0.0` on a routed network) and restrict the port with a firewall.

## HTTP API

| Method | Path | Description |
|---|---|---|
| GET / POST | `/api/telegram` · `/api/telegram/test` | Telegram counters · send a test message |
| GET | `/api/icecast` | Icecast stream state: mounts connected, bytes sent, reconnects |
| GET | `/metrics` | Prometheus metrics (see Monitoring) |
| GET | `/api/status` | scanner state, live calls, counts |
| GET | `/api/spectrum` | live spectrum and noise floor |
| GET | `/api/history?w=N` | activity waterfall (binary) |
| GET | `/api/recordings?kind=voice\|other\|review\|all&limit&offset&freq=MHz&day=YYYY-MM-DD&sort=score` | list recordings |
| GET / POST | `/api/receivers` · `/api/receivers/save` (`name`, `over`) · `/api/receivers/delete?name=` · `/api/start?rx=` · `/api/stop?rx=` · `/api/status?rx=` · `/api/spectrum?rx=` | receivers |
| GET | `/api/days?kind=` · `/api/freqtable` · `/api/lists` | days with counts · per-frequency table · lists |
| POST | `/api/freq/rule?f=MHz&rule=voice\|ignore\|auto[&label][&purge=1]` · `/api/freq/delete?f=MHz` | frequency rule / delete its recordings |
| GET / POST | `/api/list/<name>.csv` · `/api/list/<name>` (body = CSV) · `/api/list/<name>/delete` | export / import / delete a list |
| GET | `/rec/<id>.wav` · `.mp3` · `.spg` (`?dl=1` to download) | recording files |
| POST | `/api/rec/<id>/voice?v=1\|0` · `/api/rec/<id>/delete` | relabel / delete |
| POST | `/api/recordings/delete?kind=other` | delete a whole list |
| GET / POST | `/api/config` | read / save settings |
| POST | `/api/start` · `/api/stop` | start / stop (the scanner, or the satellite receiver in satellite mode) |
| POST | `/api/sat/start` (`sat_mode=sstv\|lrpt`, `sat_freq_mhz`, `sat_lrpt_variant=m2x\|m2`) · `/api/sat/stop` | satellite receiver on / back to the scanner |
| GET | `/api/sat/status` · `/api/sat/live.png` | receiver state, lock, constellation · picture in progress |
| GET | `/api/images?kind=sstv\|lrpt&limit&offset` · `/img/<id>.png` (`_thumb`, `_chN`) | decoded images |
| POST | `/api/img/<id>/delete` | delete an image |

> ⚠️ The web interface has no login. Keep it on your home network, or set **Listen address** to `127.0.0.1`.

## Several SDRs

### Several receivers in one process

Add `[rx NAME]` sections to `airband.conf` (or use **Settings → Receivers**). Every section is a scanner of
its own that starts from the settings at the top of the file and overrides only what it lists. All receivers
share one recordings folder, one storage limit, one set of frequency lists and one web page; each recording
carries the name of the receiver that made it.

```
device = rtlsdr
voice_threshold = 0.5

[rx north]
device_serial = 00000056
ranges = 118-127

[rx south]
device_serial = 00000057
ranges = 127-136
scan_mode = lists
active_lists = airports
```

Anything about the scanner can be overridden (`device`, `device_serial`, `ppm` (frequency correction, per dongle), `ranges`, `sample_rate`, gains,
thresholds, `scan_mode`, `active_lists`, `ignored`...). Recordings folder, `lists_dir`, retention and size limit,
HTTP and satellite settings are global. Overlapping ranges on several receivers are allowed: the same call is
then recorded once per receiver. The **Spectrum** page has a receiver selector; **Start/Stop** works per
receiver in Settings. Without any `[rx]` section there is one receiver named `main`.

### One instance per dongle

Alternatively run one process per dongle. Each instance needs its own
`device_serial`, `http_port` and recordings folder. `max_storage_gb` applies to each instance
separately, so the limits together must fit on the disk.

```
sudo useradd -r -G plugdev airbandscan
sudo cmake --install build
sudo cp scripts/airbandscan@.service /etc/systemd/system/
sudo install -d -o airbandscan /var/lib/airbandscan/56
printf 'device_serial = 00000056\nhttp_port = 8081\nmax_storage_gb = 5\n' |
  sudo -u airbandscan tee /var/lib/airbandscan/56/airband.conf
sudo systemctl daemon-reload
sudo systemctl enable --now airbandscan@56
```

Recordings marked **Keep** in the web UI are skipped by rotation and by bulk delete.

## Testing without an SDR

```bash
# Make a test IQ file (add --fm for narrow-band FM): voice from speech files + data tone, carrier, noise, short burst
python3 tools/make_test_iq.py test_iq.wav speech1.wav speech2.wav
# Settings → Device type "IQ WAV file", file test_iq.wav, centre 120 MHz

# Range-hopping test with a simulated SDR
ninja -C build hop_test && ./build/hop_test

# SSTV: a test picture in any mode, as audio, or FM-modulated IQ with Doppler and noise
python3 tools/make_test_sstv.py PD120 sstv.wav && ./build/airbandscan --decode-sstv sstv.wav
python3 tools/make_test_sstv.py PD180 iss_iq.wav --iq --rate 250000 --offset 40000
# → device "IQ WAV file", centre 145.76 MHz; Satellites → ISS

# Meteor LRPT: re-modulate decoded CADUs (e.g. a SatDump .cadu) as OQPSK with Doppler and noise
python3 tools/make_test_lrpt.py pass.cadu lrpt_iq.wav --snr 6 && ./build/airbandscan --decode-lrpt lrpt_iq.wav
```

## Credits

AirBandScan builds on three open-source projects:

- **[AirScope](https://github.com/SarahRoseLives/AirScope)**: SDR drivers and DSP (voice path only; ACARS, VDL2 and ADS-B removed)
- **[rtl-sdr-scanner-cpp](https://github.com/shajen/rtl-sdr-scanner-cpp)**: scanning and transmission-detection logic, ported off GNU Radio
- **[sdr-monitor](https://github.com/shajen/sdr-monitor)**: the idea for the recordings and spectrogram web pages

The SSTV and LRPT decoders are written for AirBandScan. The Meteor link parameters and MSU-MR image format follow
[SatDump](https://github.com/SatDump/SatDump) and [meteor_decoder](https://github.com/artlav/meteor_decoder).
PNG output uses [stb_image_write](https://github.com/nothings/stb) (public domain).
Docker support was contributed by [Ameer Dawood](https://github.com/ameer1234567890).

## Roadmap

Done, next, candidate and blocked items are listed in [docs/ROADMAP.md](docs/ROADMAP.md).

## Dataset capture (off by default)

Per receiver `dataset_capture = 1` saves short IQ clips (`dataset_clip_s`, 1-10 s, default 4; window `dataset_window_khz`, 10-150 kHz, default 25 -> 32 kHz IQ) of
**reliable non-voice** transmissions into `<dataset_dir>/quarantine/` as SigMF (`.sigmf-data` cf32_le + `.sigmf-meta`).
Voice and doubtful recordings are never written to disk. The only exception is the operator-declared
`dataset_nonvoice_ranges` (frequencies you state are never voice). Clips are purged when the recording is deleted or
marked as voice, and expire after `dataset_quarantine_days` (7) or when `dataset_quarantine_mb` (1024) is exceeded.
Writing is done by a background thread with a bounded queue: a slow disk drops clips, it never delays the scanner.
Confirm the type of a clip in *Not decoded* / *To review* (Signal type + Confirm), then **Export dataset** downloads a ZIP of the
confirmed clips (SigMF + manifest). `dataset_max_per_freq` (global, default 5, 0 = off) stops storing a channel once that many unlabeled clips of it wait in the
quarantine, so one spur cannot fill the quota. *Not decoded* / *To review* have "Label many at once" (frequency range + type).
Statistics: `GET /api/dataset`. Details: `docs/DATASET_SPEC.md`.

## Speech-band second opinion (off by default)

Speech buried in broadband noise (a strong carrier with weak AM modulation, SNR a few dB) often fails the full-band pitch test and
lands in *To review* or *Not decoded*. Per receiver `voice_band_filter = 1` re-checks recordings that were called "not voice"
on the 120-1100 Hz speech band only and adopts the result when it scores higher. White noise, tones, FSK data and hum stay
non-voice in the tests (`classifier_test`).

## License

[GPLv3](LICENSE), the same as the projects it is based on.


