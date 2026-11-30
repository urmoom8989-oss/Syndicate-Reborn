# Syndicate for Mac

Plays Fortnite's **iOS builds** (Chapter 1 Season 3 to Chapter 2 Season 3) on an **Apple Silicon Mac** (M1 or later),
on the Syndicate server your **Windows PC** runs. You add `.ipa` files instead of build folders.

The PC does the hosting: the Syndicate backend and the match servers only run on Windows. The Mac plays.

> First version, written without a Mac to test on. Expect to send back logs (see Troubleshooting) for a round or two.

## What you need

- An Apple Silicon Mac (Apple menu > About This Mac says "Chip: Apple M…"). Intel Macs cannot run iOS apps.
- **Decrypted, full** Fortnite iOS IPAs, one per season, of the **same version the PC uses** for that season
  (3.5, 4.5, 5.10, 6.20, 7.40, 8.50, 9.40, 10.40, 11.00, any 12.x, any 13.x). An App Store copy is encrypted and cannot run.
  A small IPA without the game's `.pak` files cannot play either: those used to be downloaded from Epic at first start.
- Apple's Command Line Tools, once, to build the app: open Terminal and run `xcode-select --install`.
- A Syndicate account for the Mac that is **not** the one signed in on the PC (signing in on the Mac signs that account
  out on the PC). Make a second player in the PC launcher.

## Build

```
cd Syndicate-Reborn/Mac
./build.sh
```

That makes `Mac/build/Syndicate.app` (drag it to Applications). Nothing is downloaded.

## Play

1. **On the PC**: open Syndicate, switch it to **ONLINE** (Offline mode turns other devices away), pick the same season,
   press **Play** and leave Fortnite in the lobby. That PC game is what keeps the match server running; the Mac's
   matches start on it. The first time, allow Node.js and Fortnite through Windows Firewall on **private networks**.
2. Find the PC's address: on the PC, Settings > Network & internet > Properties, "IPv4 address" (like `192.168.1.20`).
3. **On the Mac**: open Syndicate, enter the PC's address and press **Check connection**. Enter the Mac account's
   email and password and press **Save** (the password goes in your keychain).
4. Drop an `.ipa` on the window (or press **Add IPA…** on a season). Installing a full IPA takes a few minutes.
5. Press **Play**.

## Controls

| Key / mouse | Controller button | Usually |
|---|---|---|
| W A S D | left stick | move |
| mouse (captured) | right stick | look |
| left click (captured) | right trigger | fire |
| right click (captured) | left trigger | aim |
| space | A | jump |
| Q | B | |
| E or R | X | interact / reload |
| F | Y | |
| left shift | left stick press | sprint |
| C or left ctrl | right stick press | crouch |
| 1 / wheel down, 2 / wheel up | left / right bumper | switch weapon |
| arrows | d-pad | |
| esc | menu | |
| tab or M | options | map |
| ` (grave accent) | | capture / release the mouse |

Keyboard, mouse and a real controller are combined into one controller (choose "Keyboard + mouse" or "Controller only"
in the app to use just one). Fortnite only shows its controller layout in builds that support controllers; in the
oldest builds the mouse just taps the touch controls. Button actions follow Fortnite's own controller settings.

## How it works

- `Tools/syndicate-patch.c`: marks the game's binaries as Mac Catalyst (how iPad apps run on Apple Silicon), refuses
  encrypted IPAs, and adds `SyndicateRedirect.dylib` to the game.
- `SyndicateRedirect/SyndicateRedirect.m`: inside the game. Epic Games requests (`*.epicgames.com/.net/.dev`) go to
  `http://<PC>:3551` (the Syndicate backend), Epic host names resolve to the PC, and keyboard + mouse become a
  controller. Settings: `~/Library/Application Support/Syndicate/redirect.json`.
- `SyndicateMac/`: the SwiftUI app. Installs builds into `~/Library/Application Support/Syndicate/Builds/<season>`,
  signs them for this Mac (ad-hoc, nothing leaves the Mac) and starts them signed in with the Mac account.
- On the PC, the backend tells a device on the home network the PC's own address for the matchmaker and the match
  server (`SyndicateClassic/backend/src/Utils/syndicateLanAddress.js`) instead of 127.0.0.1.

## Not there yet

- Friends, party invites and chat (XMPP): the PC's chat server only listens to the PC itself.
- A "host only" button on the PC, so Fortnite does not have to sit in the lobby there.
- The PC's in-game Syndicate extras (STORE checkout, menu, renamed tiles) are Windows modules.

## Troubleshooting

- **Logs** (button in the app) opens `~/Library/Logs/Syndicate`. `redirect.log` lists every Epic address the game
  asked for and where it was sent. Fortnite's own log is in
  `~/Library/Containers/com.syndicate.mac.fortnite.s<season>/Data/Documents/` or `~/Library/Logs`, depending on the build.
- The game closes at once: open Console.app, look for a crash report of "Fortnite"; it names what macOS refused.
- "Cannot reach": same Wi-Fi/network? Syndicate open and ONLINE on the PC? Windows Firewall allowed for private networks?
