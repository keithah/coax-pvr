# Coax PVR for Kodi

Coax PVR is a Kodi PVR add-on for a [coax](https://github.com/keithah/coax) server. It gives Kodi live channels,
the channel guide (EPG), and channel groups from coax. Kodi plays the streams; the add-on uses coax's
client API (`/client/v1`), the one coax's own apps use.

One add-on instance connects to one coax lineup. You can run one instance, or one per lineup.

## Requirements

- Kodi 21 Omega (PVR API 8.x) or Kodi 22 Piers (PVR API 9.x). The add-on repository picks the build for your Kodi version and device.
- A coax server with the client API (`/client/v1`) that you can reach from the Kodi device:
  - on the same local network, usually with nothing to configure, or
  - from outside your network through a Cloudflare Tunnel set up in coax.
- A PVR client enabled in Kodi. Kodi enables it when you turn on the add-on.

## Install

Coax PVR installs from the Coax add-on repository, served from this repo:

- Repository zip (download this one): https://raw.githubusercontent.com/keithah/coax-pvr/main/repo.zip
- Repository index: https://raw.githubusercontent.com/keithah/coax-pvr/main/addons.xml for Kodi 22,
  https://raw.githubusercontent.com/keithah/coax-pvr/main/addons-omega.xml for Kodi 21 (checksums: add `.md5`)

1. Download `repo.zip` on the Kodi device.
2. In Kodi, open **Settings > Add-ons > Install from zip file** and pick `repo.zip`.
   Kodi installs the **Coax Add-ons** repository.
3. Open **Settings > Add-ons > Install from repository > Coax Add-ons > PVR clients > Coax PVR** and
   install it.
4. Open **Settings > Add-ons > My add-ons > PVR clients > Coax PVR** and turn it on.
   If Kodi asks to enable the PVR client or restart, say yes.
5. Open **Configure** on Coax PVR and fill in the settings below.

The current version is 0.0.4. If you installed the earlier 21.0.0, uninstall it first: Kodi never updates to a lower
number by itself, and 21.0.0 does not work with a current coax. The repository has Kodi Omega (21) and Piers (22)
builds for Linux (x86_64 and ARM64), Windows (x86_64), macOS (Apple silicon and Intel) and Android (ARM64 and 32-bit
ARM), and Kodi picks the one for your device. There are none for iOS, tvOS, 32-bit Windows or 32-bit ARM Linux.

On Kodi 21, a repository installed from an older `repo.zip` shows no build until it has updated itself to 0.1.2; or
install the current `repo.zip` over it.

The add-on is a PVR client, so after it starts Kodi shows its channels in **TV > Channels** and its guide in
**TV > Guide**.

## Configure a local coax (automatic discovery)

Leave these fields empty:

- **Coax server URL**: empty
- **Lineup ID**: empty

The add-on looks for a coax server on the local network with mDNS (DNS-SD), service name
`_coax._tcp.local`. Coax answers with its LAN address and port, and the add-on connects to the first lineup that is
turned on. This is the same kind of discovery Kodi uses for other local services, and other apps can browse
`_coax._tcp.local` too.

The add-on tries discovery when the channel list is loaded, and waits up to 1.5 seconds for an answer. If no coax
answers, it waits 30 seconds before trying again. This can pause the channel list load for up to 1.5 seconds; set
the URL by hand if you want to skip that wait.

If discovery is blocked on your network (for example by VLANs, firewall rules, or a VPN container), set the URL
by hand.

## Configure a local coax by hand

In **Configure**, set:

- **Coax server URL**: `http://<coax-ip>:7780` (use your coax port if you changed it; the default is 7780).
- **Lineup ID**: empty for the first lineup, or the lineup ID you want (for example `main`).

Leave **Coax username** and **Coax password** empty on the local network, unless **Require sign-in at home** is on in
coax's Settings > Access. Then fill them in, as for remote access below.

If you use Docker behind a VPN, the coax process needs UDP port 5353 on the LAN for automatic discovery. Coax's
`docker-compose.discovery.yml` and `docker-compose.vpn-discovery.yml` files add that LAN discovery interface. If
you do not use them, the manual URL still works.

## Configure remote access through a Cloudflare Tunnel

Coax can run its own Cloudflare Tunnel. Turn the tunnel on in coax, then use the tunnel address in Kodi:

- **Coax server URL**: the full tunnel URL with its `https://` (without it the add-on uses plain http), for example `https://coax.example.com` or
  `https://something.trycloudflare.com` (no trailing slash needed).
- **Lineup ID**: empty for the first lineup, or the lineup ID you want.
- **Coax username**: the account name from coax **Settings > Access**.
- **Coax password**: that account's password.

You need to create an account in coax first, from your home network (**Settings > Access**). An account with the
viewer role is enough. Do not put the username or password in the URL.

**How the sign-in works.** The add-on signs in only when coax asks for it, so an account you typed is not used on a
home network that needs none. It signs in once and keeps the key coax gives it, also after a restart. Kodi then shows
up in coax under **Settings > Access > Devices**, where *Revoke* ends it. The add-on signs out by itself when you change
the server URL, username or password. If the old server does not answer then, revoke the device there yourself. Your password and the key go only to the server URL you typed, never to a coax
found automatically: with a sign-in, type the URL.

**Before you share a Kodi log**, remove the stream addresses and license lines. With a sign-in, a stream address can end
in `?t=...`, which opens that one channel for up to 6 hours, and the license line of an encrypted channel can hold the
device's key (`Bearer ...`), which works until you revoke the device.

## More than one lineup

To show a second lineup in Kodi, add another instance of the add-on and give it that lineup's ID. Leave the
Server URL empty on local instances to use automatic discovery, or enter the same server URL as the first
instance. On remote instances, enter the same tunnel URL and account on each one.

If two lineups are turned on and Lineup ID is empty, the add-on uses the first turned-on lineup coax lists.


## What coax's Status page shows

With a coax that asks for it, the add-on tells it what Kodi plays: the channel and kind of stream, how long, the picture
size and frame rate, the time to the first picture and the times Kodi stopped to buffer, also for DRM channels. It goes
to your coax server only. Kodi tells it this over the same control connection as below (port 9090), so with *Allow
remote control from applications on this system* off nothing is sent.

## Report a problem

Open **Report a problem** from a channel's context menu or from **Settings > PVR & Live TV > General >
Client specific settings**. Type what happened, read the log if you like, and send. The report goes to your coax server, not
to GitHub: somebody who manages coax reads it on its web page and posts it. It needs a coax that takes reports.

The log is the end of this run's Kodi log, only the lines about this add-on and playback. Addresses, user names in
file paths and audio device names are taken out, and coax cleans it again. That is automatic and can miss things.
Send it before you restart Kodi: a restart starts a new log. There is no screenshot.
## DRM channels

Some channels are encrypted by their source, and the add-on plays the Widevine ones. Kodi plays them
straight from the source, and coax passes on the address and the keys, so it works away from home too. These plays do
not go through coax's own streaming: failover and stream limits do not apply, and coax's Status page shows them as
*direct (DRM)*. The add-on tries a channel's Widevine stream before its clear one; protected streams
keep coax's order among themselves. It plays the clear stream instead:

- **At once**, when the protected stream cannot be set up (coax answers its manifest request with an error, or not at
  all).
- **At once**, when a DASH source changes keys inside the stream (its manifest says it is protected and names no
  key). inputstream.adaptive cannot follow such keys: it plays noise and Kodi crashes. An HLS clear stream then
  goes to Kodi's own player, because it stalls in inputstream.adaptive. With no clear stream the channel does not
  play.
- **After a failed start**, when Kodi gets the stream and it does not play, a refused license for example. The add-on
  opens the channel again on its other protected stream when coax lists two (the second reads the source through
  coax, for a viewer in a place the source refuses), then on the clear stream. That lasts until Kodi restarts.
- **After a crash**, when Kodi stopped while playing a protected stream (this includes a forced quit or a power cut).
  It cannot prevent the crash. From the next start that channel uses its clear stream, for 30 days.

To see a failed start the add-on listens to Kodi's control connection on this device (JSON-RPC, port 9090); with
*Allow remote control from applications on this system* off, only the first two cases and the last one work.

- **Widevine** needs the Widevine library that inputstream.adaptive uses. If it is not installed, the add-on tries an
  unencrypted stream first.
- **FairPlay** does not play in Kodi 21 or 22. The add-on passes such a stream over for the channel's next one.

## Troubleshooting

**No channels, or an empty guide**

- Check that the Coax server URL opens in a browser on the Kodi device. On the local network, try
  `http://<coax-ip>:7780/healthz`.
- Check that the Lineup ID matches a lineup in coax. An empty Lineup ID uses the first turned-on lineup.
- Check the Kodi log for `pvr.coax:` messages. A wrong lineup ID logs a clear HTTP 404 message once.
- A saved setting applies at once. If the list still does not change, turn the PVR client off and on again in Kodi.
- The add-on needs a coax with the client API. An older coax answers HTTP 404.

**Automatic discovery finds nothing**

- Make sure the Kodi device and coax are on the same LAN, with no client isolation or VLAN blocking multicast
  UDP port 5353.
- Some Wi-Fi networks block multicast. Set the Server URL by hand instead.
- If coax runs in Docker behind a VPN, use the manual URL or the discovery compose file described above.

**Sign-in fails**

- Create an account in coax **Settings > Access** first. A fresh coax with no accounts refuses remote sign-in.
- Check the username and password in the add-on. Passwords are case-sensitive.
- Check that the tunnel is running in coax and that the tunnel URL opens in a browser.
- After a wrong username or password, or when coax has no account yet, the add-on does not try again until you change
  the server URL, username or password, or restart Kodi.
- After several failed sign-ins coax refuses more attempts for 15 minutes. The add-on waits that long.

**A remote channel will not play**

- Confirm that the tunnel URL is reachable and the account can sign in.
- A play away from home stops after 6 hours on an HLS channel. Start the channel again.
- If Kodi was revoked in coax's list of devices, it signs in again with the username and password in its settings.

## Build and development

The add-on has a Kodi-independent core (`src/core/`) with unit tests, and a thin Kodi adapter (`src/kodi/`).
`.github/workflows/build.yml` runs the core tests and builds a zip for Linux, macOS, Windows and Android, for both
Kodi versions. `docs/CI-RECIPES.md` explains it, and the manual test checklist is in `docs/integration-checklist.md`.

The repository payload (`addons.xml` for Piers, `addons-omega.xml` for Omega, their `.md5` files, `repo.zip`,
`repository.coax/` and `releases/`) is written by `scripts/package-repository.py` from the 14 zips of one *Build* run:

```sh
gh run download <run id> --dir artifacts/<run id>
python3 scripts/package-repository.py artifacts/<run id>
```

It publishes nothing unless all 14 are there, and refuses to change a published zip without a version bump.
It does not stop you publishing an older run over a newer one.
`python3 tests/test_repository.py` checks the index.

Licensed GPL-2.0-or-later (see `LICENSE`).
