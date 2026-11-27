# Third-party code & attribution

This repository is a merge of two upstream projects. Every file's origin:

## From [06066060606060/P4can-universal-unlock](https://github.com/06066060606060/P4can-universal-unlock) (tag `3.35.3`, GPL-3.0-or-later)

Everything except the files listed below — the full upstream codebase serves as the baseline.
Upstream's own README is preserved at `docs/README-upstream-v3.35.3.md`.

## From [baicyber/P4can-No-Reboot](https://github.com/baicyber/P4can-No-Reboot) (v3.29.3, MIT)

Copied **byte-identical**:

- `p4_uplink.h` — Wi-Fi uplink relay (AP+STA + NAPT + DNS sync)
- `feifan_capture.h` — standalone capture ring buffer (PSRAM-first)

## Written for this merge

- `tlssc_norestart.h` — Banned Car + TLSSC Restore + anti-restart replay module.
  Re-implemented because upstream removed the equivalent code in v3.31 and the
  No-Reboot rebootfix binary is closed-source. Behaviour sources:
  - Patch formula, window parameters and NVS layout match the v3.29.3 open source byte-for-byte;
  - Wake re-arm semantics follow the No-Reboot rebootfix README and the author's
    upstream PR #15 (10 Hz / 60 s / 600 frames / 2 s yield / single-shot NVS cache);
  - The 15 s 0x331-gap wake trigger was recovered by disassembling the official
    `v3.29.3-alight-shift-gpio-rebootfix` binary (its `wakeRearms` counter is reproduced).
- `web_api.h` additions, both dashboard cards, `can_runtime.h` / `p4_network.h` /
  `.ino` wiring — written for this merge in the upstream code style.

## License chain

- Whole project: GPL-3.0-or-later (upstream's stated license), see `LICENSE`.
- `p4_uplink.h`, `feifan_capture.h`: MIT per the No-Reboot repository license.
- Upstream credits: SmartShift originates from
  [kl79613/P4Can-automatic-shifting](https://github.com/kl79613/P4Can-automatic-shifting).
