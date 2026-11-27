# P4can-universal-noreboot

**P4-CAN Universal Unlock `v3.35.3-norestart2`** — upstream v3.35.3 with the No-Reboot (anti-restart) feature ported back on top, plus Wi-Fi uplink and standalone packet capture.

> 中文说明：[README.zh-CN.md](README.zh-CN.md)

## What this is

This is **not** a fork of one project — it merges the best of two:

| Source | What was taken |
| --- | --- |
| [06066060606060/P4can-universal-unlock](https://github.com/06066060606060/P4can-universal-unlock) tag `3.35.3` | The entire upstream v3.35.3 codebase as the baseline: lighting page, CAN GPIO settings, SmartShift, battery preheating (beta), R79 injection fix, FSD visualisation, service mode, zh-CN dashboard, 3-controller TWAI driver, and all upstream fixes |
| [baicyber/P4can-No-Reboot](https://github.com/baicyber/P4can-No-Reboot) `v3.29.3` + rebootfix | The **TLSSC anti-restart** feature (and the Banned-Car / TLSSC-Restore primitives it depends on), plus the **Wi-Fi uplink relay** and **standalone packet capture** page that upstream does not have |

Since upstream v3.31 the Banned Car / TLSSC Restore code and the dedicated `0x331` path were **removed** upstream — but the anti-restart feature is built exactly on those. They were therefore rebuilt as a self-contained module (`tlssc_norestart.h`) with its own NVS namespace `tlsscnr`, leaving upstream's `features` blob untouched.

## What was done in this merge

**Copied verbatim from No-Reboot (byte-identical):**
- `p4_uplink.h` — Wi-Fi uplink relay (AP+STA + NAPT + DNS sync)
- `feifan_capture.h` — standalone capture ring buffer (PSRAM-first, 16k rows)

**Re-written from scratch (new code, behaviour-matched to the originals):**
- `tlssc_norestart.h` (~460 lines) — Banned Car + TLSSC Restore + anti-restart replay. The upstream equivalent was deleted in 3.31, and No-Reboot's rebootfix binary is closed-source, so the module was re-implemented from documented behaviour: the 3.29.3 open source (patch formula, window parameters, NVS layout — byte-for-byte equal) and the rebootfix README/PR #15 semantics.
- `web_api.h` additions — `/api/tlssc-nr/*`, `/api/wifi/uplink`, `/api/capture/*` handlers (294 added lines, 0 deletions)
- Both dashboards — three new settings cards injected (337 added lines each, 0 deletions)

**Wiring glue (minimal, additive only):**
- `can_runtime.h` — one `case 0x331` observer + three capture observe points (upstream's CAN-B dispatch table has **no** `0x331` case, so nothing is shadowed)
- `p4_network.h` — start Wi-Fi as `WIFI_AP_STA` when the uplink relay is enabled
- `P4can-universal-noreboot.ino` — config load, replay task spawn, uplink loop tick, version string

Full details: [MERGE_EN.md](MERGE_EN.md) (English) / [MERGE.md](MERGE.md) (Chinese).

## How the anti-restart feature works

A "banned" vehicle's AP computer latches `0x331 DAS_autopilotConfig` **once at boot**. Upstream only did read-modify-write on frames the car itself sends — so at the moment the AP computer boots, no patched frame exists on the bus, the car latches "banned", and every power cycle needs a manual vehicle restart. The anti-restart module moves the patch **before** the AP computer reads its config:

1. **Cache the genuine frame.** Every `0x331` frame the car sends is stored (latest one, NVS, written at most once per power cycle).
2. **Patch one byte.** `byte0 = (orig & 0xC0) | 0x1B` — top 2 flag bits preserved, low 6 bits forced to the TLSSC-unlock value. Minimal footprint, nothing else in the frame is touched.
3. **Replay at the right moment.** A 60 s replay window (10 Hz, ≤600 frames) opens when:
   - the device boots and CAN-B becomes ready;
   - the bus recovery epoch changes, or the whole bus goes silent then resumes (vehicle slept and woke);
   - **`0x331` resumes after >15 s of silence** — the vehicle head unit restarted while the bus stayed alive. (This trigger was recovered by disassembling the closed-source rebootfix binary; its counter appears as `wakeRearms` in the status JSON/UI.)
4. **Stop as soon as the car takes over.** When the car's own `0x331` returns fresh, replay stops immediately; after the window expires or 600 frames are sent it stops permanently. Transmission goes through the shared TX-barrier mutex with a 2 s yield when busy — busy is counted as "yielded", not "failed".

Result: the AP computer reads the unlock-enabled config the moment it boots, the consistency check passes, Summon/TLSSC works, and **no vehicle restart is needed**. Action is gated on both *Banned Car* **and** *TLSSC Restore* being enabled; with no cached frame nothing is ever sent.

## Firmware

Prebuilt binaries are in the [Releases](../../releases) page (`-ota.bin` for web-UI update, `-full.bin` for first flash / brick recovery, `en` and `zh` variants). SHA-256 in the release notes and `manifest.json`.

- Target: ESP32-P4 (rev 3.x / postv3), **32 MB flash**, partition scheme `app5M_fat24M_32MB` — same layout as existing No-Reboot firmware, so **OTA cross-upgrade works both ways** and NVS settings survive.
- ⚠️ **32 MB boards only.** Flashing a 16 MB board will brick it.
- Build: `arduino-cli` with esp32 core **3.3.12** (3.3.13 renamed TWAI HAL symbols and will not compile). `tools/build_local.sh` builds both variants.

## Safety & verification checklist (before driving)

1. Version on the settings page must read `v3.35.3-norestart2`.
2. Three new cards present: TLSSC anti-restart / Wi-Fi uplink / Packet capture.
3. Enable Banned Car + TLSSC Restore; wait for `cacheValid=true` (`cacheHex` byte0 in `xx1B` form).
4. `replayFail` and `echoFail` must stay **0**; `replayBusy > 0` is normal yielding.
5. After a sleep/wake cycle `wakeRearms` increments and replay covers the window; the vehicle head unit must **not** restart.
6. Test on private/enclosed grounds. Do not use lighting/driving-affecting features on public roads.

## License

GPL-3.0-or-later, following the upstream project's stated license (see [LICENSE](LICENSE)). The two verbatim-copied No-Reboot modules are MIT (its repo license); their headers retain the original notices. Upstream's own README is preserved at [docs/README-upstream-v3.35.3.md](docs/README-upstream-v3.35.3.md).

## Credits

- [06066060606060/P4can-universal-unlock](https://github.com/06066060606060/P4can-universal-unlock) — upstream base (GPL-3.0)
- [baicyber/P4can-No-Reboot](https://github.com/baicyber/P4can-No-Reboot) — anti-restart concept, rebootfix behaviour spec, Wi-Fi uplink & capture modules (MIT)
- [kl79613/P4Can-automatic-shifting](https://github.com/kl79613/P4Can-automatic-shifting) — SmartShift (via upstream)
