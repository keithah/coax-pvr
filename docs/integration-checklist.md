# Integration checklist vs a coax dev server (Plan B Task B5)

Manual, recorded per release. Source of truth: coax repo
`docs/superpowers/plans/2026-12-14-kodi-pvr-addon-plan.md`, Task B5.
Wire shapes: Plan A §A1 ≡ Plan B §B1 (`src/core/Types.h` header).

1. Channels/numbers/groups match coax `/output` M3U for the lineup.
2. EPG populates now→+3d; titles/subtitles/episode numbers sane
   (wire season/episode 0 → Kodi −1 sentinel, never shown as "0").
3. TS tune plays via Kodi (realtime, no long buffering).
4. Clear-HLS lineup tune plays titles/audio tracks through
   inputstream.adaptive.
5. **DRM:** only if Plan-A Task 5 data + D-A1 Option 1/2 landed.
   Otherwise verify explicitly that the channel arrives as
   `ts`/bridge-clear and plays, and that the translator's DRM branch
   is covered by fixtures only — state which in the release notes.
6. Renumber a channel in coax ⇒ Kodi uid binding survives, number
   updates, no duplicate channel.
7. **Stream-limit slate:** exhaust provider lines with other
   clients ⇒ TS channel shows the 10 s "stream limit" clip;
   a DRM-direct channel (if any) demonstrably does **not** — the
   accounting tradeoff is observed, not assumed (see README).
8. Clean-machine load test per OS (macOS: quarantine/`xattr` on the
   unsigned dylib ⚠; Windows: AV false-positive check on the
   self-hosted zip). Still unverified until done.
